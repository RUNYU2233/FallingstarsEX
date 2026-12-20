// ⚠️ 必须先 windows.h 再 #undef DrawText，才能引入 YRpp（见各模块统一约定）。
#include <windows.h>
#undef DrawText

#include "RunwayTakeoff.h"

#include <Core/Logging.h>
#include <Core/Module.h>
#include <Core/Macro.h>   // DEFINE_HOOK / R（寄存器访问）
#include <Core/FPUGuard.h> // atof 前强制就近舍入，避免 Debug CRT strtox 断言

#include <objbase.h>   // CoInitializeEx / CoRegisterClassObject / IClassFactory

#include <AircraftClass.h>   // TechnoClass/TechnoTypeClass（GetTechnoType/GetCoords/SetHeight）
#include <BuildingClass.h>   // 目的地类型诊断：机场是建筑
#include <UnitClass.h>
#include <InfantryClass.h>
#include <Unsorted.h>        // Unsorted::LeptonsPerCell
#include <MapClass.h>        // MapClass::Instance.TryGetCellAt / GetCellFloorHeight
#include <CellClass.h>       // CellClass::Coord2Cell

#include <map>
#include <vector>
#include <string>
#include <string.h>    // _stricmp / memcpy
#include <stdlib.h>    // atof
#include <math.h>      // sqrt

// ===========================================================================
// RunwayTakeoff —— 新运动类型「跑道起飞」的地基实现（见 RunwayTakeoff.h 的完整说明）
//
// 本文件当前阶段（第 2 步：速度曲线 + 地面滑跑）：
//   · 在进程内注册新 CLSID，使 Locomotor={4A58274F-...} 能被引擎解析
//   · 工厂内部创建【引擎原生 Fly 运动对象】，再给它单独装一份私有 vtable
//     （只改 [16] Process → 我们的入口；引擎共享 vtable 不动，别的飞机不受影响）
//   · Process 入口里先跑原版 Process，再执行状态机：滑跑 → 爬升 → 巡航 → 进近
//   · 解析每单位的 Acceleration / VMCL / AirborneFlightSpeed / DropLength
//   · 俯仰（VXL 抬头/低头）在下一步接入
// ===========================================================================

namespace FS
{
	namespace RunwayTakeoff
	{
		// -------------------------------------------------------------------
		// CLSID
		// -------------------------------------------------------------------
		// 原版 Fly = {4A582746-9839-11D1-B709-00A024DDAFD1}（.rdata 0x7E9A80）
		static const GUID s_FlyClsid =
		{ 0x4A582746, 0x9839, 0x11D1, { 0xB7, 0x09, 0x00, 0xA0, 0x24, 0xDD, 0xAF, 0xD1 } };

		// 本模块：沿用同一 GUID 段，取原版未占用的 0x4F 号
		static const GUID s_OurClsid =
		{ 0x4A58274F, 0x9839, 0x11D1, { 0xB7, 0x09, 0x00, 0xA0, 0x24, 0xDD, 0xAF, 0xD1 } };

		static DWORD s_cookie     = 0;      // CoRegisterClassObject 返回的注册凭据
		static bool  s_registered = false;
		static LONG  s_refCount   = 0;       // 类工厂引用计数（进程内常驻）
		static int   s_created    = 0;       // 已创建的运动对象数量（诊断）

		bool IsRegistered() { return s_registered; }

		// ===================================================================
		// 「跑道起飞」行为实现（第 2 步）
		//
		// 机制（★ 不碰任何 vtable）：
		//   挂钩【引擎共享的 Fly::Process】内部"移动之后"那个点（0x4CCBC4），
		//   在那里按"单位类型是否配了 RunwayTakeoff"决定是否接管 ——
		//   没配的类型立刻原样返回，所以其他飞机完全不受影响。
		//   ⚠ 早期版本给对象装"私有 vtable 拷贝"，但引擎/工具链可能靠 vtable 地址
		//     判断运动类型身份（YRpp 的 locomotion_cast 就是这么做的），有风险，已弃用。
		//
		// 字段偏移（对 gamemd.exe 反汇编实测，基准 = ILocomotion* 指针，
		//   它等于对象基址 + 4；对应 FlyLocomotionClass 的成员）：
		//     +0x08 宿主单位(FootClass*)      +0x18 目标坐标(CoordStruct)
		//     +0x30 HasMoveOrder(char)        +0x34 FlightLevel(int)
		//     +0x3C TargetSpeed(double)       +0x44 CurrentSpeed(double)
		//     +0x4C IsTakingOff(char)         +0x4D IsLanding(bool)
		//   Process 的 ABI：__stdcall，第一个（也是唯一）栈参数就是 ILocomotion*
		//   （函数以 `ret 4` 返回）—— 所以我们的入口可以写成普通 __stdcall 函数。
		//
		// 行为（按用户规格）：
		//   滑跑    ：把高度压在原地不动，速度按 Acceleration 从 0 涨到 VMCL
		//             （只写速度字段 "TargetSpeed/CurrentSpeed"）
		//   爬升    ：继续按 Acceleration 涨到 AirborneFlightSpeed 后停止加速
		//   巡航    ：保持 AirborneFlightSpeed
		//   进近    ：距目标 <= DropLength 格 → 按反向 Acceleration 减速，最低 VMCL
		//   结束    ：落地（IsLanding）后交还原版行为
		// ===================================================================
		// 挂钩点：Fly::Process 内"移动之后"（0x4CCBC4，被覆盖的 2 字节是 `mov eax,[esi]`）
		static constexpr uintptr_t HookAddr_ProcessPost = 0x4CCBC4u;

		// ---- 原始内存读写（偏移见上）----
		inline double RdDbl(void* p, int off)
		{ double v = 0.0; memcpy(&v, static_cast<char*>(p) + off, sizeof(v)); return v; }
		inline void   WrDbl(void* p, int off, double v)
		{ memcpy(static_cast<char*>(p) + off, &v, sizeof(v)); }
		inline void*  RdPtr(void* p, int off)
		{ void* v = nullptr; memcpy(&v, static_cast<char*>(p) + off, sizeof(v)); return v; }
		inline int    RdInt(void* p, int off)
		{ int v = 0; memcpy(&v, static_cast<char*>(p) + off, sizeof(v)); return v; }
		inline float  RdFloat(void* p, int off)
		{ float v = 0.0f; memcpy(&v, static_cast<char*>(p) + off, sizeof(v)); return v; }
		inline BYTE   RdByte(void* p, int off)
		{ return *reinterpret_cast<BYTE*>(static_cast<char*>(p) + off); }
		inline void   WrByte(void* p, int off, BYTE v)
		{ *reinterpret_cast<BYTE*>(static_cast<char*>(p) + off) = v; }
		inline void   RdCoord(void* p, int off, CoordStruct& c)
		{ memcpy(&c, static_cast<char*>(p) + off, sizeof(CoordStruct)); }

		enum LocoOffset
		{
			Off_HostUnit     = 0x08,
			Off_MovingDest   = 0x18,
			Off_HasMoveOrder = 0x30,
			Off_FlightLevel  = 0x34,
			Off_TargetSpeed  = 0x3C,
			Off_CurrentSpeed = 0x44,
			Off_IsTakingOff  = 0x4C,
			Off_IsLanding    = 0x4D,
		};

		enum Phase { Ph_Idle = 0, Ph_Roll, Ph_Climb, Ph_Cruise, Ph_Approach, Ph_Loiter, Ph_Hold };

		struct FlightState
		{
			DWORD  UnitId = 0;
			int    Phase  = Ph_Idle;
			double Speed  = 0.0;   // 我们命令的速度（与单位 Speed= 同量纲）
			DWORD  HoldZ  = 0;     // 滑跑时压住的高度（leptons）
			int    Frames = 0;     // 本阶段已过帧数
			int    LogAt  = 0;     // 遥测节流
			// ---- 盘旋（停滞时不"停住"，而是绕圈飞）----
			double LoiterAngle = 0.0;        // 圆周角（弧度）
			int    LoiterX = 0;              // 圆心（世界坐标）
			int    LoiterY = 0;
			int    LoiterPointX = 0;         // 我们最后设给引擎的圆周点（用于识别"玩家下了新命令"）
			int    LoiterPointY = 0;
			// ---- 俯仰（VXL 姿态）----
			double Pitch = 0.0;              // 当前俯仰角（弧度，正 = 抬头）
			// ---- 匀速爬升（把"高度"从"速度"里解耦出来）----
			double ClimbLimitZf = 0.0;       // 我们允许的高度（浮点累加，避免取整丢步）
			int    ClimbLimitZ  = 0;
			bool   ClimbLimiting = false;    // true = 正在压制高度
			int    ClimbLimitFrames = 0;     // 压制累计帧数（封顶用，防止长时间被按在低空）
			int    LandedCooldown = 0;       // 落地后的冷却帧（期间不重新接管）
			int    DestDist = -1;            // 到目的地的平面距离（leptons；-1 = 目标无效），仅诊断用
			// ---- 进近（下滑道：距目标 X 格起同时下降 + 减速，到目标点正好 VMCL + 最低离地高度）----
			double DescendAcc = 0.0;         // 下降量累加（leptons，浮点避免取整吃掉速率）
			double GlideZf = 0.0;            // 下滑道指令高度（leptons，只降不升）
			double GlideV  = 0.0;            // 下滑道指令速度（归一化，只减不增）
			int    ApproachStartZ = 0;       // 进入进近时的高度（下滑道上端点）
			double ApproachV0 = 0.0;         // 进入进近时的速度（减速上端点，归一化）
			bool   Touchdown = false;        // ★ 已进入【触地段】（放到地面这一段）
			int    TouchdownFrames = 0;      // ★ 触地段已过帧数
			int    BestDist = -1;            // ★ 本次进近见过的最小剩余距离（绕圈检测用）
			int    StallFrames = 0;          // ★ 距离不再缩小的持续帧数（>阈值 = 压不进去）
			double SafeClimbAcc = 0.0;       // ★ 低空保命爬升的累加量（leptons）
			bool   WasAlive = true;          // ★ 上一帧还活着？（飞机没了就打一行诊断日志）
			int    ApproachCooldown = 0;     // 复飞后的冷却帧（期间不再尝试进近，否则会原地反复触发）
			int    ReleaseCooldown = 0;      // ★ 主动交还控制权后的观察期（帧）；>0 期间一个字段都不写
			int    ApproachAttempts = 0;     // ★ 已进近次数（第 2 次超时后不再复飞，直接强制落地）
			bool   Surrendered = false;      // ★ true = 多次进近仍落不下 → 彻底交还原版，不再接管
		};
		static std::vector<FlightState> s_flight;

		// 本项目约定 60 帧 = 1 秒（与转场/战旗模块一致）
		static constexpr double TicksPerSecond = 60.0;
		static constexpr int    RollMaxFrames  = 900;  // 滑跑兜底上限（约 15 秒）
		// 爬升阶段"先低空加速、后爬升"的最长等待（帧）；超时无条件开始爬
		static constexpr int    ClimbHoldMaxFrames = 180;  // 3 秒
		// 高度压制的最长总时长（帧）：防止爬升率配得太小时飞机被长时间按在低空
		//   （旧注释写的理由是"会撞地形"，⚠ 该说法无实证且与 YR 机制矛盾，已删除）
		static constexpr int    ClimbLimitMaxFrames = 300; // 5 秒
		// 落地后的冷却帧：这段时间内不重新接管（让引擎把滑行/停放走完）
		static constexpr int    LandedCooldownFrames = 300; // 5 秒
		// 复飞后的冷却帧：期间不再尝试进近（否则距离条件仍成立会原地反复触发）
		static constexpr int    ApproachCooldownFrames = 300; // 5 秒

		// ★ 交还落地前的最后一段（触地）：到点/压到最低高度一段时间后/第 2 次进近超时，
		//   不再要求"正好飞到目标点上"，直接把高度一路放到地面。
		static constexpr int    TouchdownHoldFrames = 240;  // 压到最低高度后再等多久就强行触地（4 秒）
		static constexpr int    TouchdownMaxFrames  = 300;  // 触地段最长 5 秒，超了就彻底交还引擎
		static constexpr int    TouchdownSlack      = 16;   // 判定"已接地"的余量（leptons）
		// 低空保命线（格）：低于它就不"复飞"，巡航时也会主动按 ClimbRate 拉起来。
		// ★ 引擎自己【不会】爬升（反汇编：Fly 只在起降升降期间改高度），必须我们来做。
		//   （不是"防撞"——YR 没有碰撞体积，飞机按 FlightLevel 飞，撞不了地形。）
		static constexpr int    SafeCells           = 4;
		// 绕圈检测：这么久"剩余距离没有再缩小"就判定压不进去 → 直接触地（帧）
		static constexpr int    StallHoldFrames     = 120;  // 2 秒

		// ---- 贴地判定 / 盘旋参数 ----
		//   高度 <= 地面高度 + 2 格 视为"贴地（含机场停机台）"
		static constexpr int    GroundSlackCells = 2;
		static constexpr int    LoiterRadiusCells = 4;    // 盘旋半径（格）
		static constexpr int    LoiterStepFrames  = 18;   // 每 18 帧把圆周点推进一次（约 0.3 秒）
		static constexpr double LoiterAngleStep   = 0.70; // 每次推进约 40°
		// 减速到 VMCL 之后仍没落地的容忍时间（帧）。
		// 默认 10 秒：给足直线进近的距离，超时才"复飞"重新来一遍（开着盘旋时则转盘旋）。
		static constexpr int    ApproachHoldFrames = 600;
		// ★ 主动交还控制权后的观察期（帧）：这段时间我们一个字段都不写，完全交给引擎落地。
		//   到期仍未落地（引擎自己没接手）→ 回到巡航，重新进近（第 2 次超时则强制落地）。
		static constexpr int    ReleaseHoldFrames = 240;   // 4 秒

		inline bool SpeedSane(double v) { return (v > -1.0 && v < 5000.0); }


		/// <summary>是否贴地（在地面/跑道/停机台上，而不是在空中）。</summary>
		static bool IsNearGround(TechnoClass* pUnit)
		{
			if (!pUnit)
				return false;
			const CoordStruct c = pUnit->GetCoords();
			const int floorZ = MapClass::Instance.GetCellFloorHeight(c);
			return pUnit->GetHeight() <= floorZ + GroundSlackCells * static_cast<int>(Unsorted::CellHeight);
		}

		/// <summary>本类型的"盘旋速度"（归一化）：按配置的百分比取巡航速度，且不低于下限。</summary>
		static double LoiterSpeedOf(const TypeCfg* cfg, double vmclRaw, double airborneRaw)
		{
			const double frac = static_cast<double>(cfg->LoiterSpeed) / 100.0;
			const double v = airborneRaw * frac;
			return (v > vmclRaw) ? v : vmclRaw;
		}

		static const char* PhaseName(int p)
		{
			switch (p)
			{
			case Ph_Roll:     return "滑跑";
			case Ph_Climb:    return "爬升";
			case Ph_Cruise:   return "巡航";
			case Ph_Approach: return "进近";
			case Ph_Loiter:   return "盘旋";
			case Ph_Hold:     return "贴地保持";
			default:          return "待机";
			}
		}

		static FlightState* FindFlight(DWORD id)
		{
			for (FlightState& f : s_flight)
				if (f.UnitId == id)
					return &f;
			return nullptr;
		}

		// ===================================================================
		// 俯仰（VXL 前端抬起 / 低下）
		//
		// ── 为什么是 RotateX ──────────────────────────────────────────────
		//   Fly::Draw_Matrix(0x4CF610) 的本体实测：
		//     0x4CF688  call 0x5AF1A0   = Matrix3D::RotateZ  ← 朝向（yaw）
		//     0x4CF6B8  call 0x5AEF60   = Matrix3D::RotateX  ← 俯仰（pitch，角度取 [宿主单位+0x328]）
		//   ⇒ 绕 X 轴旋转就是"抬头/低头"，且与 YRpp 的 Matrix3D::RotateX 完全一致，直接调它即可。
		//
		// ── 角度单位 = 弧度（实测，不是度）────────────────────────────────
		//   RotateX 内部的 sin/cos(0x4CACB0 / 0x4CAD00) 第一步是
		//     fld [esp+4]; fmul dword [0x8223B0]
		//   而常量 0x8223B0 = 2607.594482 = 16384 / 2π ⇒ 输入是【弧度】，内部换成 16384 步圆周表。
		//   （Draw_Matrix 里那句 `(idx&0x1F)-8` 再乘常量 0x7E4408 = -π/16 也是弧度制的旁证。）
		//   ⇒ 用户词条里写"度"，内部统一乘 Deg2Rad。
		// ===================================================================
		static constexpr double Deg2Rad = 3.14159265358979323846 / 180.0;

		/// <summary>当前阶段想要的俯仰角（弧度）；
		/// 滑跑后段（速度过了 70%VMCL）就开始慢慢抬头，爬升保持抬头，进近低头。</summary>
		static double TargetPitch(const TypeCfg* cfg, int phase, double speedNorm, double vmclNorm)
		{
			switch (phase)
			{
			case Ph_Roll:
			{
				if (vmclNorm <= 0.0)
					return 0.0;
				const double ratio = speedNorm / vmclNorm;
				if (ratio <= 0.7)
					return 0.0;
				const double t = (ratio > 1.0) ? 1.0 : ((ratio - 0.7) / 0.3);
				return cfg->PitchUp * Deg2Rad * t;
			}
			case Ph_Climb:    return cfg->PitchUp   * Deg2Rad;   // 抬头爬升
			case Ph_Approach: return -cfg->PitchDown * Deg2Rad;  // 低头进近
			default:          return 0.0;                        // 巡航 / 待机 / 盘旋：放平
			}
		}

		/// <summary>每帧把当前俯仰向目标值靠近（限速率，避免姿态瞬变）。</summary>
		static void UpdatePitch(FlightState* st, const TypeCfg* cfg, int phase, double speedNorm, double vmclNorm)
		{
			const double target = TargetPitch(cfg, phase, speedNorm, vmclNorm);
			const double maxStep = cfg->PitchRate * Deg2Rad / TicksPerSecond;
			const double diff = target - st->Pitch;
			if (diff > maxStep)
				st->Pitch += maxStep;
			else if (diff < -maxStep)
				st->Pitch -= maxStep;
			else
				st->Pitch = target;
		}

		// ===================================================================
		// 匀速爬升：把"高度"从"速度"里解耦出来
		//
		// 问题：引擎的 Fly 是「速度到位就把飞机拉到飞行高度」，两者绑在一起。
		//   ⇒ 速度一提上去，飞机"噌"地就窜到高空（用户原话："升高太快"）；
		//     想让它爬得柔和就只能压加速度，可那样水平加速又太肉（"加速度太小"）。
		//
		// 解法：Process 钩子在【引擎算完这一帧的位移/高度之后】执行 ——
		//   我们读一下引擎想把它放在多高，如果比"按 ClimbRate 匀速爬能达到的高度"还高，
		//   就把它拉回来。等到我们额定的高度追上引擎的值，就不管了（自然放手）。
		//   ⇒ 不需要知道引擎的目标高度是多少，也不必碰任何配置上限。
		// ===================================================================
		static void BeginClimbLimit(TechnoClass* pUnit, FlightState* st, const TypeCfg* cfg)
		{
			st->ClimbLimitZf  = static_cast<double>(pUnit->GetHeight());
			st->ClimbLimitZ   = static_cast<int>(st->ClimbLimitZf);
			st->ClimbLimiting = (cfg->ClimbRate > 0.0);
			st->ClimbLimitFrames = 0;
		}

		static void ApplyClimbLimit(TechnoClass* pUnit, FlightState* st, const TypeCfg* cfg)
		{
			if (!st->ClimbLimiting)
				return;

			// ── 保命闸 1：太贴近地面时【绝不】压制 ──────────────────────────
			//   ⚠ 旧注释写"贴地飞会一头撞上地形/树/建筑，用户实测飞一半坠毁"——
			//     【这条没有实证，且和 YR 的机制矛盾】：YR 没有碰撞体积，飞机按
			//     FlightLevel 飞，撞不了地形。保留这个闸的真实理由是：
			//     压制高度本来只是为了"爬得柔和"，贴地时继续压制没有意义，
			//     还可能把我们自己的下滑道/进近判据搞乱 ⇒ 贴地就放手。
			//     "飞机掉没了的真实原因"由死亡诊断日志（OnLocoProcess 顶部）去查。
			const int groundZ = MapClass::Instance.GetCellFloorHeight(pUnit->GetCoords());
			if (pUnit->GetHeight() <= groundZ + GroundSlackCells * static_cast<int>(Unsorted::CellHeight))
			{
				st->ClimbLimiting = false;
				return;
			}

			// ── 保命闸 2：压制总时长封顶 ─────────────────────────────────
			//   爬升率配得太小时，飞机可能长时间被按在低空。超过上限直接放手，
			//   观感次要、不坠机为主。
			if (++st->ClimbLimitFrames > ClimbLimitMaxFrames)
			{
				st->ClimbLimiting = false;
				return;
			}

			const int engineH = pUnit->GetHeight();

			// ★ 安全阀：额度若落后当前高度一大截（>1 格），说明这之前根本没在压制
			//   （比如"先低空加速后爬升"的那段），此时直接对齐当前高度，
			//   否则一进入压制就会把飞机猛地拽回起点高度 —— 高度突然掉一截，非常难看。
			if (st->ClimbLimitZ + static_cast<int>(Unsorted::CellHeight) < engineH)
			{
				st->ClimbLimitZf = static_cast<double>(engineH);
				st->ClimbLimitZ  = engineH;
				return;
			}

			// 用浮点累加、取整时下取，避免每帧截断把速率吃掉
			st->ClimbLimitZf += cfg->ClimbRate * static_cast<double>(Unsorted::CellHeight) / TicksPerSecond;
			st->ClimbLimitZ  = static_cast<int>(st->ClimbLimitZf);

			if (st->ClimbLimitZ >= engineH)
			{
				st->ClimbLimiting = false;   // 追上了引擎想要的高度 → 放手，之后完全交给引擎
				return;
			}
			pUnit->SetHeight(static_cast<DWORD>(st->ClimbLimitZ));
		}

		// ===================================================================
		// 进近下降 = 【下滑道】（用户规格：距目标 X 格开始下降，到目标点正好到最低高度）
		//
		//   指令高度 = 最低离地高度 + (进入高度 - 最低离地高度) × (剩余距离 / X)
		//     · 距目标 X 格（DropLength）时：指令高度 = 进入高度（刚开始降）
		//     · 到达目标点时          ：指令高度 = 最低离地高度（DescendMinCells 格）
		//   ⇒ 高度、速度同时随剩余距离收敛，观感就是一条稳定的下滑线。
		//
		// ★ 两个"只降不升 / 只减不增"的单调闸：
		//   飞机会绕圈（转弯半径导致），绕出去时剩余距离会【变大】，
		//   若直接按公式取值会出现"下降中又爬升 / 减速中又加速"这种抽风行为，
		//   所以指令量只取历史最小值。
		// ★ 仍然按 DescendRate（格/秒）限速：下滑道比配置更陡也不会一头扎下去。
		// ===================================================================
		static void ApplyApproachDescend(TechnoClass* pUnit, FlightState* st, const TypeCfg* cfg,
			double dist, double dropDist)
		{
			const CoordStruct me = pUnit->GetCoords();
			const int groundZ = MapClass::Instance.GetCellFloorHeight(me);
			const int floorZ  = groundZ + cfg->DescendMinCells * static_cast<int>(Unsorted::CellHeight);

			// ---- 1) 更新下滑道指令高度（只降不升）----
			const double frac = (dist >= dropDist) ? 1.0 : ((dist > 0.0) ? (dist / dropDist) : 0.0);
			const double startZ = static_cast<double>(st->ApproachStartZ);
			const double wantZ  = static_cast<double>(floorZ) + (startZ - static_cast<double>(floorZ)) * frac;
			if (wantZ < st->GlideZf)
				st->GlideZf = wantZ;
			if (st->GlideZf < static_cast<double>(floorZ))
				st->GlideZf = static_cast<double>(floorZ);

			const int curH = pUnit->GetHeight();
			const int goalH = static_cast<int>(st->GlideZf);
			if (curH <= goalH)
				return;                          // 已经达到（或低于）指令高度：保持

			// ---- 2) 直接贴合指令高度（★ 不再按 DescendRate 限速）----
			//   高度和速度都是"剩余距离"的函数 ⇒ 减速与下降天然同步。
			//   旧版按 DescendRate(格/秒) 限速，结果速度早就减到 VMCL 了、高度才降了 1/3
			//   （15:46 日志：速度 0.19 时高度还有 1036）—— 用户指出"你这是先减速再降落"。
			//   下滑道本身很平缓（约 6°），单帧变化量很小，不需要限速；
			//   只留一个"单帧最多降 6 格"的防瞬移闸门。
			int target = goalH;
			const int maxStep = 6 * static_cast<int>(Unsorted::CellHeight);
			if (curH - target > maxStep)
				target = curH - maxStep;
			pUnit->SetHeight(static_cast<DWORD>(target));
		}

		// ===================================================================
		// 目的地类型诊断
		//
		// ★ 为什么需要它（15:46 那次日志的实证结论）：
		//   · 高度下不到"地面+1格"以下：引擎给飞行中的飞机维持了离地 1 格(256)的下限，
		//     我们的 SetHeight 会被顶回来（高度 1191→663 后纹丝不动，663=地面407+256）；
		//   · 写 IsLanding(+0x4D) 无效：日志全程"降落=0"，引擎自己会清掉。
		//   ⇒ 能不能真正落地，取决于【目的地是不是引擎认可的降落点（机场建筑）】。
		//     所以这里把 Destination 的实际类型打出来：看到"地图格"就说明目的地不是
		//     可降落点 —— 那 YR 永远不会让它落地，得换思路（把目的地指向机场）。
		// ===================================================================
		static const char* DestKindName(AbstractClass* p)
		{
			if (!p)
				return "无";
			if (abstract_cast<BuildingClass*>(p))
				return "建筑(机场?)";
			if (abstract_cast<AircraftClass*>(p))
				return "飞机";
			if (abstract_cast<UnitClass*>(p))
				return "车辆";
			if (abstract_cast<InfantryClass*>(p))
				return "步兵";
			if (abstract_cast<CellClass*>(p))
				return "地图格";
			return "其它";
		}

		// ===================================================================
		// 找机场（停靠点）
		//
		// ★ 这才是"他就是不降落"的底层原因：YR 的飞机只有在【有停靠点】时才会落地，
		//   AircraftClass::DockNowHeadingTo 就是它要去的机场；没有机场，
		//   引擎永远不会走落地流程（我们写 IsLanding 也被清掉，15:46 日志已证伪）。
		//   ⇒ 降落的必要条件：给它一个机场（BuildingTypeClass::Helipad=yes，
		//     例如 GAAIRC：Helipad=yes / NumberOfDocks=4）。
		// ===================================================================
		static BuildingClass* FindAirfieldFor(TechnoClass* pUnit)
		{
			const CoordStruct me = pUnit->GetCoords();
			BuildingClass* best = nullptr;
			double bestD = 1.0e18;
			for (BuildingClass* pB : BuildingClass::Array)
			{
				if (!pB || !pB->Type || !pB->Type->Helipad)
					continue;
				if (pB->Owner != pUnit->Owner)          // 只找自己家的
					continue;
				if (!pB->IsAlive || pB->InLimbo)
					continue;
				const CoordStruct c = pB->GetCoords();
				const double dx = static_cast<double>(c.X - me.X);
				const double dy = static_cast<double>(c.Y - me.Y);
				const double d  = dx * dx + dy * dy;
				if (d < bestD)
				{
					bestD = d;
					best  = pB;
				}
			}
			return best;
		}

		/// <summary>当前目的地的类型名（用于日志）；取不到返回"无"。</summary>
		static const char* DestKindOf(TechnoClass* pUnit)
		{
			if (FootClass* pFoot = abstract_cast<FootClass*>(pUnit))
				return DestKindName(pFoot->Destination);
			return "无";
		}

		// ===================================================================
		// 触地段：降到"引擎允许的最低高度"就交还
		//
		// ★ 15:46 日志实证：引擎给飞行中的飞机维持【离地 1 格(256)】的下限，
		//   我们想压到"地面+16"根本压不下去（高度卡在 663=地面407+256 纹丝不动），
		//   写 IsLanding 也没用（日志全程"降落=0"，引擎自己清掉）。
		//   ⇒ 所以这里不再硬降到地面，而是降到 floorZ（== 引擎那条下限）就算到位，
		//     立刻交还引擎；能不能真落地取决于目的地是不是可降落点（见 DestKindOf）。
		//
		//   返回 true = 已压到最低可飞高度（调用方收尾：交还引擎 + 冷却）。
		// ===================================================================
		static bool ApplyTouchdown(TechnoClass* pUnit, FlightState* st, const TypeCfg* cfg)
		{
			const CoordStruct me = pUnit->GetCoords();
			const int groundZ = MapClass::Instance.GetCellFloorHeight(me);
			const int floorZ  = groundZ + cfg->DescendMinCells * static_cast<int>(Unsorted::CellHeight);
			const int curH    = pUnit->GetHeight();

			if (curH <= floorZ + TouchdownSlack)
				return true;                     // 已压到最低可飞高度（引擎下限）

			double rate = (cfg->DescendRate > 0.0) ? cfg->DescendRate : cfg->ClimbRate;
			if (rate <= 0.0)
				rate = 5.0;                      // 配置没给下降率时的兜底

			st->DescendAcc += rate * static_cast<double>(Unsorted::CellHeight) / TicksPerSecond;
			const int whole = static_cast<int>(st->DescendAcc);
			if (whole <= 0)
				return false;
			st->DescendAcc -= whole;

			int target = curH - whole;
			if (target < floorZ)
				target = floorZ;
			pUnit->SetHeight(static_cast<DWORD>(target));
			return false;
		}

		// ===================================================================
		// 低空保命：主动爬升
		//
		// ★ 为什么必须我们来做（这一条有反汇编实证）：
		//   Fly 只在"起降升降"期间改高度，巡航时高度纹丝不动。
		//   所以"复飞（把速度拉回巡航）"并不会让飞机爬起来，它会一直贴着地形飞。
		//
		// ★ 不改会怎样【目前没有实证，别照抄旧注释的结论】：
		//   旧代码注释里"贴地飞会撞地形坠毁"的说法是以前拍脑袋写的 —— YR 的飞机
		//   按 FlightLevel 飞、没有碰撞体积，不会撞山撞树。所以这里拉起高度的理由是
		//   【复飞后必须真的爬回去，否则我们自己的下滑道/进近判据会在低空反复触发】，
		//   而不是"防撞"。飞机掉没了的真实原因由上面的死亡诊断日志去查。
		// ===================================================================
		static void MaintainSafeAltitude(TechnoClass* pUnit, FlightState* st, const TypeCfg* cfg)
		{
			const CoordStruct me = pUnit->GetCoords();
			const int groundZ = MapClass::Instance.GetCellFloorHeight(me);
			const int safeZ   = groundZ + SafeCells * static_cast<int>(Unsorted::CellHeight);

			const int curH = pUnit->GetHeight();
			if (curH >= safeZ)
			{
				st->SafeClimbAcc = 0.0;
				return;
			}

			double rate = (cfg->ClimbRate > 0.0) ? cfg->ClimbRate : 5.0;
			st->SafeClimbAcc += rate * static_cast<double>(Unsorted::CellHeight) / TicksPerSecond;
			const int whole = static_cast<int>(st->SafeClimbAcc);
			if (whole <= 0)
				return;
			st->SafeClimbAcc -= whole;

			int target = curH + whole;
			if (target > safeZ)
				target = safeZ;
			pUnit->SetHeight(static_cast<DWORD>(target));
		}

		/// <summary>下滑道指令速度（归一化）：等减速曲线，距目标 X 格起减，到目标点正好 VMCL。</summary>
		static double GlideSpeedOf(const FlightState* st, double vmcl, double dist, double dropDist)
		{
			const double frac = (dist >= dropDist) ? 1.0 : ((dist > 0.0) ? (dist / dropDist) : 0.0);
			const double v0 = (st->ApproachV0 > vmcl) ? st->ApproachV0 : vmcl;
			// v² 随距离线性 ⇒ 恒定减速度：v(D)=v0，v(0)=VMCL
			const double vv = vmcl * vmcl + (v0 * v0 - vmcl * vmcl) * frac;
			return (vv > 0.0) ? sqrt(vv) : vmcl;
		}

		// ---- 俯仰：本帧要【多加】到引擎俯仰角上的数值（弧度）----
		//
		// ★★ 为什么是"加一个角度"而不是"改出参矩阵" —— 这次的血泪史：
		//   第一版我挂 Draw_Matrix 尾部 0x4CF80D（`mov ecx,0xC`），打算先 memcpy 出参矩阵
		//   再 RotateX。结果 `R->Stack(0x3C)` 读出来的 this 是垃圾（0x3FFF），
		//   RdPtr 立刻崩在 memcpy —— 说明我对 hook 点 ESP 的推导是错的。
		//   ⇒ 教训：**不要在函数中间靠"相对 esp 的偏移"取参数**，栈帧推算太容易错。
		//   改挂 0x4CF6AD（就是下面那条 `mov eax,[ecx+0x328]`）：
		//     · eax = 引擎自己的俯仰角 float；下一句就 `push eax; call RotateX`
		//     · 绕**同一根轴**旋转是可交换的 ⇒ 转 a 再转 b 完全等价于转 (a+b)
		//     · 所以只要把 eax 改成 `原角度 + 我们的角度`，一个字节的栈都不用碰！
		//     · this 直接取 esi（Draw_Matrix 全程 esi = ILocomotion*），
		//       与已跑通的 Process 钩子是同一个来源，实测可靠。
		/// <summary>返回本帧要叠加的俯仰角（弧度）；0 = 不介入。</summary>
		double PitchRadFor(void* pLoco, void* pUnitRaw)
		{
			if (!pLoco || !pUnitRaw)
				return 0.0;

			TechnoClass* pUnit = static_cast<TechnoClass*>(pUnitRaw);
			TechnoTypeClass* pType = pUnit->GetTechnoType();
			if (!pType || !pType->ID[0])
				return 0.0;

			const TypeCfg* cfg = GetTypeCfg(pType->ID);
			if (!cfg || !cfg->PitchEnabled)
				return 0.0;                  // 没配 RunwayTakeoff 的机型：一个字节都不碰

			FlightState* st = FindFlight(pUnit->UniqueID);
			if (!st)
				return 0.0;

			return st->Pitch;                // 只是个 float，加不上也不会写坏任何引擎数据
		}

		void* HostUnitOf(void* pLoco)
		{
			return pLoco ? RdPtr(pLoco, Off_HostUnit) : nullptr;
		}

		static void WriteSpeeds(void* loco, double s)
		{
			WrDbl(loco, Off_TargetSpeed, s);
			WrDbl(loco, Off_CurrentSpeed, s);
		}

		static void RemoveFlight(DWORD id)
		{
			for (size_t i = 0; i < s_flight.size(); ++i)
				if (s_flight[i].UnitId == id) { s_flight.erase(s_flight.begin() + i); return; }
		}


		// ---- 每帧状态机（在引擎原生 Process 之后执行）----
		void OnLocoProcess(void* loco)
		{
#ifdef FS_NO_RUNWAYTAKEOFF
			(void)loco;
			return;                     // ★ 不含本功能的版本：一个字段都不写
#else
			if (!loco)
				return;

			void* pUnitRaw = RdPtr(loco, Off_HostUnit);
			if (!pUnitRaw)
				return;
			TechnoClass* pUnit = static_cast<TechnoClass*>(pUnitRaw);

			TechnoTypeClass* pType = pUnit->GetTechnoType();
			if (!pType || !pType->ID[0])
				return;

			const TypeCfg* cfg = GetTypeCfg(pType->ID);
			if (!cfg)                 // 该类型没开跑道起飞 → 原版行为，不插手
				return;
			if (cfg->Accel <= 0.0 || cfg->Vmcl <= 0.0 || cfg->Airborne <= 0.0)
			{
				static bool s_cfgWarned = false;
				if (!s_cfgWarned)
				{
					s_cfgWarned = true;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 参数不完整（需要 Acceleration / VMCL / AirborneFlightSpeed 都 > 0），已跳过\n",
						pType->ID);
				}
				return;
			}

			const double tgt = RdDbl(loco, Off_TargetSpeed);
			const double cur = RdDbl(loco, Off_CurrentSpeed);
			if (!SpeedSane(tgt) || !SpeedSane(cur))
			{
				static bool s_offWarned = false;
				if (!s_offWarned)
				{
					s_offWarned = true;
					FS_LOG("[FallingStars] RunwayTakeoff: !! [%s] 速度字段读值异常(TargetSpeed=%.1f CurrentSpeed=%.1f)，"
						"为安全起见已停止接管（不再写运动对象字段）\n", pType->ID, tgt, cur);
				}
				return;
			}

			const bool takingOff = (RdByte(loco, Off_IsTakingOff) != 0);
			const bool landing   = (RdByte(loco, Off_IsLanding) != 0);

			const DWORD id = pUnit->UniqueID;
			FlightState* st = FindFlight(id);
			if (!st)
			{
				FlightState fresh;
				fresh.UnitId = id;
				s_flight.push_back(fresh);
				st = &s_flight.back();
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 接管单位 id=%u（初始 目标速度=%.3f 实际=%.3f 起飞=%d 降落=%d，均为归一化值）\n",
					pType->ID, static_cast<unsigned>(id), tgt, cur, takingOff ? 1 : 0, landing ? 1 : 0);
			}

			// ===================================================================
			// ★ 死亡诊断（本轮新增）
			//   "飞机消失/坠毁"到底是谁干的，现在没有实证，不再猜。
			//   这里在"上一帧还活着、这一帧没了"的那一刻把全部状态打出来：
			//   阶段 / 高度 / 地面 / 速度 / 距目标 / 是否在触地段 / 降落标志
			//   ⇒ 下一轮照着这行日志就能定位，不用再拍脑袋。
			// ===================================================================
			{
				const bool aliveNow = (pUnit->IsAlive != 0) && (pUnit->Health > 0) && !pUnit->InLimbo;
				if (st->WasAlive && !aliveNow)
				{
					const CoordStruct dc = pUnit->GetCoords();
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! 飞机没了 | 阶段=%s 高度=%d 地面=%d "
						"速度=%.2f(≈%.1f) 距目标=%d 触地段=%d 我们置位降落=%d 引擎降落标志=%d 起飞标志=%d 坐标=(%d,%d,%d)\n",
						pType->ID, PhaseName(st->Phase), pUnit->GetHeight(),
						MapClass::Instance.GetCellFloorHeight(dc),
						st->Speed, st->Speed * static_cast<double>(pType->Speed), st->DestDist,
						st->Touchdown ? 1 : 0,
						cfg->ForceLand ? 1 : 0,
						landing ? 1 : 0, takingOff ? 1 : 0,
						dc.X, dc.Y, dc.Z);
				}
				st->WasAlive = aliveNow;
			}

			// ★ 已"彻底交还原版"的飞机：一个字段都不写（速度/高度/阶段全交给引擎）。
			//   例外 1：引擎再次进入起飞流程（玩家下了新的起飞/移动令）→ 解除交还，重新接管；
			//   例外 2：全程接管模式（默认开）下根本不会走到这里 —— 永不交还。
			if (st->Surrendered && !cfg->AlwaysControl)
			{
				if (!takingOff)
					return;
				st->Surrendered      = false;
				st->ApproachAttempts = 0;
				st->ReleaseCooldown  = 0;
				st->ApproachCooldown = 0;
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 引擎再次进入起飞流程 → 解除交还，重新接管\n", pType->ID);
			}
			if (st->Surrendered)      // 全程接管：交还标志作废，继续自己控
			{
				st->Surrendered = false;
				st->ApproachAttempts = 0;
				st->Phase = Ph_Cruise;
			}

			// ===================================================================
			// ★ 量纲归一化（本轮修的根因）
			//
			// 反汇编实证：引擎把这两个字段当【归一化速度】用 —— Fly 自己的代码里
			//   0x4CE80F  mov dword ptr [esi+0x40], 0
			//   0x4CE816  mov dword ptr [esi+0x44], 0x3FF00000
			// 即把 +0x40 处的 double 写成 1.0（0x3FF0000000000000）= 正常巡航速度。
			// 所以「与 rules 的 Speed= 同量纲的绝对速度」必须除以该机型 Speed：
			//     归一化值 = 绝对速度 / Speed
			// 本机型 Speed=24、AirborneFlightSpeed=24 → 写 1.0（正好等于原版巡航）；
			// VMCL=12 → 0.5。之前直接写 24 等于让它飞 24 倍速，转弯跟不上 → 半径炸裂。
			// ===================================================================
			const double typeSpeed = (pType->Speed > 0) ? static_cast<double>(pType->Speed) : 1.0;
			const double norm  = 1.0 / typeSpeed;
			const double vmcl  = cfg->Vmcl * norm;       // 归一化下限（起飞/落地最小速度）
			const double airb  = cfg->Airborne * norm;   // 归一化巡航速度（正常 = 1.0）
			const double accel = cfg->Accel * norm;      // 每秒的归一化加速度（滑跑）
			// 爬升阶段可以给一个独立的（通常更大的）水平加速度：速度猛涨、高度慢慢爬
			const double climbAccel = ((cfg->ClimbAccel > 0.0) ? cfg->ClimbAccel : cfg->Accel) * norm;

			const double dt = 1.0 / TicksPerSecond;
			const double dst = static_cast<double>(cfg->DropLength) * Unsorted::LeptonsPerCell;

			// ===================================================================
			// ★★ 引擎一旦进入【落地流程】→ 立刻完全交还控制权，一个字段都不再写。
			//
			//   以前只在「进近」分支里检查 landing，巡航阶段检测不到 ⇒
			//   引擎想降落时我们还在每帧强制写 1.5 倍速 → 和引擎打架 →
			//   飞机冲过目标点、降不下来 → 直接在目的地坠毁
			//   （用户实测原话："直接到达目的地并坠毁，而不是距目的地 X 格就减速下降"）。
			//   落地后还有一小段冷却期，免得飞机在地面滑行时又被 Ph_Idle 重新接管。
			// ===================================================================
			if (landing)
			{
				if (st->Phase != Ph_Idle)
				{
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 检测到引擎降落流程 → 立刻交还控制权（不再干预速度/高度）\n",
						pType->ID);
				}
				st->Phase          = Ph_Idle;
				st->Speed          = 0.0;
				st->ClimbLimiting  = false;
				st->LandedCooldown = LandedCooldownFrames;
			}
			else if (st->LandedCooldown > 0)
			{
				--st->LandedCooldown;
			}

			if (st->ApproachCooldown > 0)
				--st->ApproachCooldown;      // 复飞冷却：期间不再尝试进近

			// ★ 主动交还窗口：这段时间**完全不干预**（不写速度、不写高度、不切阶段），
			//   让引擎自己的落地流程跑完。到期仍未落地 → 视进近次数决定"复飞"还是"彻底交还"。
			//   ⚠ 全程接管模式（默认开）下【不走这条】：交还过一次就出事（15:46 实证），
			//     所以只要有交还计数就立刻清零、继续自己控。
			if (st->ReleaseCooldown > 0 && cfg->AlwaysControl)
				st->ReleaseCooldown = 0;

			if (st->ReleaseCooldown > 0)
			{
				if (--st->ReleaseCooldown == 0)
				{
					// 引擎正在落地 / 已经落地 / 或者已经进近两次都没成 → 彻底交还，本架不再接管
					if (landing || IsNearGround(pUnit))
					{
						st->Surrendered = true;
						st->Pitch       = 0.0;
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 交还观察期结束（引擎已接管落地/已落地）→ 保持交还，本架不再接管\n",
							pType->ID);
					}
					else if (st->ApproachAttempts >= 2)
					{
						// 两次进近都交还了还是落不下（例如目标点根本不是可降落点）→
						// 别再和引擎抢方向盘了，彻底交还原版，避免"无限盘旋/无限复飞"。
						st->Surrendered = true;
						st->Pitch       = 0.0;
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! 交还观察期结束仍未落地（已进近 %d 次）"
							"→ 彻底交还原版行为，本架不再接管\n", pType->ID, st->ApproachAttempts);
					}
					else
					{
						// 第一次没成功：拉回巡航复飞，隔一会儿再试一次
						st->Phase            = Ph_Cruise;
						st->Speed            = airb;
						st->ClimbLimiting    = false;
						st->DescendAcc       = 0.0;
						st->Touchdown        = false;
						st->TouchdownFrames  = 0;
						st->ApproachCooldown = ApproachCooldownFrames;
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 交还观察期结束仍未落地 → 复飞回巡航，%d 帧后再次进近\n",
							pType->ID, ApproachCooldownFrames);
					}
				}
			}
			else if (!landing)
			switch (st->Phase)
			{
			case Ph_Idle:
			{
				if (st->LandedCooldown > 0)
					break;                 // 刚落地：先让引擎把滑行/停放走完，别急着重新接管

				// ★ 触发条件：不再只等 IsTakingOff（实测引擎对它一直是 0）——
				//   只要这个机型「有移动指令 / 已经在动 / 引擎判定在起飞」就接管。
				const bool hasMoveOrder = (RdByte(loco, Off_HasMoveOrder) != 0);
				const bool movingNow    = (cur > 0.01);      // 归一化后 >0.01 即视为在动
				if (takingOff || hasMoveOrder || movingNow)
				{
					// ★ 滑跑只在【真的贴地 + 速度还没起来】时才做 ——
					//   空中把速度压到 0 会失速坠毁，低空高速掠过时也绝不能往下压。
					if (IsNearGround(pUnit) && cur < vmcl)
					{
						st->Phase  = Ph_Roll;
						st->Speed  = 0.0;
						st->HoldZ  = static_cast<DWORD>(pUnit->GetHeight());
						st->Frames = 0;
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 开始滑跑（压高度于 %u，加速到 VMCL=%.1f）\n",
							pType->ID, static_cast<unsigned>(st->HoldZ), cfg->Vmcl);
					}
					else
					{
						// 已经在空中（例如运输机/空中刷出）→ 不压高度、不减速，
						// 直接从"当前速度"起步往上加速（保命优先）。
						st->Phase  = Ph_Climb;
						st->Speed  = (cur > vmcl) ? cur : vmcl;
						st->Frames = 0;
						BeginClimbLimit(pUnit, st, cfg);
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 不满足滑跑（高度=%d 实际速度=%.2f）→ 直接加速到 %.1f\n",
							pType->ID, pUnit->GetHeight(), cur, cfg->Airborne);
					}
				}
				break;
			}

			case Ph_Roll:
			{
				++st->Frames;

				// ★ 保命检查：一旦引擎把飞机抬离地面（滑跑没压住），立刻放弃滑跑，
				//   并保证命令速度不低于 VMCL —— 绝不在空中出现"速度被压到很低"。
				if (!IsNearGround(pUnit) && st->Frames > 3)
				{
					st->Phase  = Ph_Climb;
					st->Speed  = (cur > vmcl) ? cur : vmcl;
					st->Frames = 0;
					BeginClimbLimit(pUnit, st, cfg);
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! 滑跑中已离地（高度=%d）→ 立刻转爬升，不再压速度\n",
						pType->ID, pUnit->GetHeight());
					break;
				}

				// ★★ 这里的 clamp 必须用【归一化】阈值：下面所有比较/写入都在归一化量纲里
				//    （旧版写成 cfg->Vmcl（绝对速度 12）→ 归一化下 = 12 倍巡航 → "达到 VMCL 就窜出去"）
				st->Speed += accel * dt;
				if (st->Speed > vmcl)
					st->Speed = vmcl;

				pUnit->SetHeight(st->HoldZ);      // ★ 滑跑：先压住高度，不让它拔起来
				WriteSpeeds(loco, st->Speed);

				if (st->Speed >= vmcl)
				{
					st->Phase  = Ph_Climb;
					st->Frames = 0;
					BeginClimbLimit(pUnit, st, cfg);
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 达到 VMCL → 抬头离地，继续加速到 %.1f\n",
						pType->ID, cfg->Airborne);
				}
				else if (st->Frames > RollMaxFrames)
				{
					// 兜底：超时还没到 VMCL → 别再压了，直接转爬升（保命）
					st->Phase  = Ph_Climb;
					st->Speed  = (cur > vmcl) ? cur : vmcl;
					st->Frames = 0;
					BeginClimbLimit(pUnit, st, cfg);
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! 滑跑超时（%d 帧仍未到 VMCL）→ 转爬升\n",
						pType->ID, RollMaxFrames);
				}
				break;
			}

			case Ph_Climb:
			{
				++st->Frames;

				// 速度：用【爬升加速度】往巡航速度冲（可以和滑跑加速度分开调）
				st->Speed += climbAccel * dt;
				if (st->Speed > airb)
					st->Speed = airb;    // ★ 同样必须是归一化值（旧版写 cfg->Airborne 导致瞬间飙到 24 倍速）
				if (st->Speed < vmcl)                 // ★ 空中速度下限（防失速）
					st->Speed = vmcl;
				WriteSpeeds(loco, st->Speed);

				// ★ 高度：先【低空加速】，速度基本到位后才开始爬。
				//   原因：爬升角 = 垂直速率 / 水平速度 —— 速度低的时候爬升，轨迹最陡。
				//   先把速度拉起来再爬，观感就是"平飞加速 → 缓慢爬升"，和真飞机起飞一致。
				//   兜底：万一速度迟迟上不去（配置极端），3 秒后无条件开始爬，避免一直贴地飞。
				const bool mayClimb = (st->Speed >= airb * 0.9) || (st->Frames > ClimbHoldMaxFrames);
				if (mayClimb)
					ApplyClimbLimit(pUnit, st, cfg);

				// ★ 没在压制高度的那些帧，照样保命（低于 SafeCells 格主动拉起来）
				if (!st->ClimbLimiting)
					MaintainSafeAltitude(pUnit, st, cfg);

				if (st->Speed >= airb)
				{
					st->Phase = Ph_Cruise;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 到达 AirborneFlightSpeed=%.1f → 停止加速，转入巡航\n",
						pType->ID, cfg->Airborne);
				}
				break;
			}

			case Ph_Cruise:
			{
				WriteSpeeds(loco, airb);

				// 若速度已经到顶、但高度还没爬到引擎想要的位置，继续按 ClimbRate 匀速补齐
				ApplyClimbLimit(pUnit, st, cfg);

				// ★ 低空保命：低于 SafeCells 格就主动拉起来（引擎自己不会爬升；
				//   不拉的话复飞只是"贴着地形平飞"，我们自己的进近判据会在低空反复触发）
				MaintainSafeAltitude(pUnit, st, cfg);

				// 距目标 <= DropLength 格 → 进近
				//
				// ★★ 目的地坐标的取法（两轮踩坑才定下来）：
				//   ① `AbstractClass::GetDestination()` —— 【实测不可用】：
				//      对 Aircraft 它返回的是飞机自己的坐标，于是距离恒为 0，
				//      飞机刚起飞就误判"已到达"直接进近（日志里"距目标 0.0 格"）。
				//   ② 最终采用 `FootClass::Destination`（引擎真正在用的目标指针）→ GetCoords()。
				//      ⚠ TechnoClass 是 FootClass 的【基类】，要用 abstract_cast 下转型才能访问。
				//   ③ 拿不到再退回 Fly 的私有字段 MovingDestination(+0x18)。
				CoordStruct dest {};
				if (FootClass* pFoot = abstract_cast<FootClass*>(pUnit))
				{
					if (pFoot->Destination)
						dest = pFoot->Destination->GetCoords();
				}
				if (!dest.X && !dest.Y)
					RdCoord(loco, Off_MovingDest, dest);

				const CoordStruct me = pUnit->GetCoords();
				if (dest.X || dest.Y)
				{
					const double dx = static_cast<double>(dest.X - me.X);
					const double dy = static_cast<double>(dest.Y - me.Y);
					const double dist = sqrt(dx * dx + dy * dy);
					st->DestDist = static_cast<int>(dist);

					// ★ 距离为 0（目标就压在脚下）说明取得的目标是无效的 —— 别据此进近，
					//   否则会像以前那样"刚起飞就减速"。
					if (dist > 1.0 && dist <= dst && st->ApproachCooldown <= 0)
					{
						st->Phase  = Ph_Approach;
						st->Frames = 0;
						st->DescendAcc = 0.0;
						// ★ 下滑道上端点：进入进近瞬间的高度/速度（后面按剩余距离线性插值到
						//   「最低离地高度 + VMCL」）
						st->ApproachStartZ = pUnit->GetHeight();
						st->GlideZf        = static_cast<double>(st->ApproachStartZ);
						st->ApproachV0     = (cur > vmcl) ? cur : vmcl;
						st->GlideV         = st->ApproachV0;
						st->Touchdown      = false;      // 触地段标志：每次进近重来
						st->TouchdownFrames = 0;
						st->BestDist       = -1;         // 绕圈检测：重新记录最小距离
						st->StallFrames    = 0;
						st->SafeClimbAcc   = 0.0;
						++st->ApproachAttempts;      // ★ 进近次数（第 2 次超时后强制落地，不再无限复飞）
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 距目标 %.1f 格（阈值 %d）→ 减速并下降（最低 VMCL=%.1f，离地保底 %d 格，第 %d 次进近，目的地类型=%s）\n",
							pType->ID, dist / Unsorted::LeptonsPerCell, cfg->DropLength,
							cfg->Vmcl, cfg->DescendMinCells, st->ApproachAttempts, DestKindOf(pUnit));
					}
				}
				else
				{
					st->DestDist = -1;      // 目标无效：日志里能看到（-1 = 引擎没给目的地）
				}
				break;
			}

			case Ph_Approach:
			{
				// ★ 高度：主动下降（引擎不会自己降）→ 走【下滑道】，见 ApplyApproachDescend。
				//   ⚠ 触地段期间不跑下滑道：两条高度逻辑同时写会互相打架
				//   （15:46 日志里高度卡在 663 不动就是这个）。
				if (!st->Touchdown)
					ApplyApproachDescend(pUnit, st, cfg, static_cast<double>(st->DestDist), dst);

				// ★★ 每帧重算到目标的距离（原来只在巡航里算，进近期间用的是"进入时"的旧值，
				//   而飞机绕圈时那个值永远不变 ⇒ 下面的"最后减速"判据会失效）。
				{
					CoordStruct dest {};
					if (FootClass* pFoot = abstract_cast<FootClass*>(pUnit))
					{
						if (pFoot->Destination)
							dest = pFoot->Destination->GetCoords();
					}
					if (!dest.X && !dest.Y)
						RdCoord(loco, Off_MovingDest, dest);
					const CoordStruct me = pUnit->GetCoords();
					if (dest.X || dest.Y)
					{
						const double ddx = static_cast<double>(dest.X - me.X);
						const double ddy = static_cast<double>(dest.Y - me.Y);
						st->DestDist = static_cast<int>(sqrt(ddx * ddx + ddy * ddy));
					}
				}

				// ★★★ 速度策略 v3（用户规格）：**距目标 X 格（DropLength）开始减速，
				//   到达目标点时正好是 VMCL** —— 用的是恒定减速度曲线（v² 随距离线性），
				//   而不是"到最后一小段才急刹"。同时"只减不增"：绕圈导致剩余距离变大时
				//   不会又加速回去。
				const double finalDrop = cfg->FinalDropCells * static_cast<double>(Unsorted::LeptonsPerCell);
				double want = GlideSpeedOf(st, vmcl, static_cast<double>(st->DestDist), dst);
				if (st->DestDist >= 0 && static_cast<double>(st->DestDist) <= finalDrop)
					want = vmcl;                     // ★ 最后一小段：就是 VMCL
				if (want < st->GlideV)
					st->GlideV = want;               // 只减不增
				if (st->GlideV < vmcl)
					st->GlideV = vmcl;

				if (st->Speed > st->GlideV)
				{
					st->Speed -= accel * dt;         // 按配置的 Acceleration 反向减速
					if (st->Speed < st->GlideV)
						st->Speed = st->GlideV;
				}
				if (st->Speed < vmcl)
					st->Speed = vmcl;                // ★ 空中速度下限（防失速）
				WriteSpeeds(loco, st->Speed);

				if (landing)
				{

					st->Phase  = Ph_Idle;      // 交还原版：真正落地
					st->Speed  = 0.0;
					st->Frames = 0;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 进入落地 → 交还引擎原版落地流程\n", pType->ID);
					break;
				}

				// 进近计时（无论速度多少，进了进近就开始计）
				++st->Frames;

				// ===================================================================
				// ★★★★ 主动交还落地（本轮修的【根因】）
				//
				//   反汇编实证（gamemd.exe）：
				//     · Fly::Process(0x4CCB40) 与它的移动子函数里**没有任何一处直接改写
				//       Location.Z**，高度只在"起降升降"（IsElevating, +0x5C）期间被引擎改动；
				//     · IsLanding(+0x4D) 在整段 Fly 代码里**只有读、没有写**（全 .text 扫描确认），
				//       它由 AircraftClass 侧置位，Fly 只是照着执行。
				//   ⇒ 旧版"降到最低离地高度，然后等着引擎来落地"是等不到的：
				//      引擎没有收到任何"该落地了"的信号，飞机就一直以最低高度绕着目标飞，
				//      10 秒后走超时 → 复飞 → 爬升 → 再进近 → 无限循环
				//      ＝ 用户看到的"降不下来 + 一直在盘旋"。
				//
				//   现在：够近 + 够低（或第 2 次进近仍超时）→ 交还控制权；
				//   并按 RunwayTakeoffForceLand（默认 yes）替引擎把 IsLanding 置位，
				//   让引擎自己的落地升降流程接手最后这一段。
				// ===================================================================
				const int groundZ2 = MapClass::Instance.GetCellFloorHeight(pUnit->GetCoords());
				const int floorZ2  = groundZ2 + cfg->DescendMinCells * static_cast<int>(Unsorted::CellHeight);
				// ★ 放宽到"最低离地高度 + 2 格"：下滑道在绕圈时只会降到 3 格左右，
				//   按原来的 +1 格判定永远差一点点，触地段就永远启动不了
				//   （用户实测"只能下降一段"就是这个）。
				const bool lowEnough   = (pUnit->GetHeight()
					<= floorZ2 + 2 * static_cast<int>(Unsorted::CellHeight));

				// ★ 绕圈检测：距离不再缩小 = 压不进目标点 → 别再耗了，直接触地
				if (st->DestDist >= 0)
				{
					if (st->BestDist < 0 || st->DestDist < st->BestDist - 32)
					{
						st->BestDist    = st->DestDist;
						st->StallFrames = 0;
					}
					else
					{
						++st->StallFrames;
					}
				}
				const bool stalling = (st->StallFrames >= StallHoldFrames);

				const double tdDist    = cfg->TouchdownCells * static_cast<double>(Unsorted::LeptonsPerCell);
				const bool nearEnough  = (st->DestDist >= 0 && static_cast<double>(st->DestDist) <= tdDist);
				const bool giveUp      = (st->ApproachAttempts >= 2 && st->Frames >= ApproachHoldFrames);

				// ===================================================================
				// ★★★★ 触地段：把"盘旋"这个毛病直接掐掉
				//
				//   反汇编实证（gamemd.exe）：
				//     · Fly 的移动子函数里没有任何一处直接改写 Location.Z(+0xA4)，
				//       高度只在"起降升降"（IsElevating, +0x5C）期间被引擎改动；
				//     · IsLanding(+0x4D) 在整段 Fly 代码里只有读、没有写（全 .text 扫描确认），
				//       它由 AircraftClass 侧置位，Fly 只是照着执行。
				//   ⇒ "降到最低高度然后等引擎来落地"永远等不到；
				//     而"必须飞到目标点正上方才落地"又因为转弯半径永远做不到 ⇒ 无限盘旋。
				//   现在：进入触地段后自己把高度一路放到地面，并置位 IsLanding 让引擎收尾。
				// ===================================================================
				if (!st->Touchdown && (nearEnough || stalling
					|| (lowEnough && st->Frames >= TouchdownHoldFrames) || giveUp))
				{
					st->Touchdown       = true;
					st->TouchdownFrames = 0;
					if (cfg->ForceLand)
						WrByte(loco, Off_IsLanding, 1);
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 进入【触地】段（距目标=%d 高度=%d 地面=%d 目的地类型=%s%s%s）→ 降到最低可飞高度后交还\n",
						pType->ID, st->DestDist, pUnit->GetHeight(), groundZ2, DestKindOf(pUnit),
						stalling ? "【绕圈压不进去】" : "",
						giveUp ? "【第 2 次进近超时兜底】" : "");
				}

				if (st->Touchdown)
				{
					// 速度：收到底（VMCL）—— 与"到目标点就是 VMCL"的口径一致
					if (st->Speed > vmcl)
					{
						st->Speed -= accel * dt;
						if (st->Speed < vmcl)
							st->Speed = vmcl;
					}
					WriteSpeeds(loco, st->Speed);

						if (ApplyTouchdown(pUnit, st, cfg))
						{
							st->Touchdown      = false;
							st->ClimbLimiting  = false;
							st->Frames         = 0;
							st->TouchdownFrames = 0;

							// ★ 找机场：有停靠点才可能真正落地
							AircraftClass* pAir = abstract_cast<AircraftClass*>(pUnit);
							BuildingClass* preDock = pAir ? pAir->DockNowHeadingTo : nullptr;
							BuildingClass* dock = cfg->AutoDock
								? (preDock ? preDock : FindAirfieldFor(pUnit))
								: nullptr;

							FS_LOG("[FallingStars] RunwayTakeoff: [%s] 到位（高度=%d 地面=%d 目的地类型=%s "
								"已指派机场=%s 找到机场=%s）\n",
								pType->ID, pUnit->GetHeight(), groundZ2, DestKindOf(pUnit),
								preDock ? (preDock->Type ? preDock->Type->ID : "?") : "无",
								dock ? (dock->Type ? dock->Type->ID : "?") : "无");

							if (dock)
							{
								// 有机场 → 把目的地指过去，交给引擎完成停靠落地
								// （这是 YR 原生链路；没有机场时绝不走这条，避免"无场可降"出事）
								pUnit->SetDestination(dock, true);
								st->Phase          = Ph_Idle;
								st->Speed          = 0.0;
								st->LandedCooldown = LandedCooldownFrames;
								FS_LOG("[FallingStars] RunwayTakeoff: [%s] → 目的地指向机场 %s，交还引擎完成停靠落地\n",
									pType->ID, dock->Type ? dock->Type->ID : "?");
								break;
							}

							if (cfg->AlwaysControl)
							{
								// ★ 全程接管：不交还，转【贴地保持】——我们继续控高度和速度
								st->Phase = Ph_Hold;
								st->Speed = vmcl;
								WriteSpeeds(loco, st->Speed);
								FS_LOG("[FallingStars] RunwayTakeoff: [%s] 已压到最低可飞高度（高度=%d 地面=%d）"
									"→ 转入【贴地保持】，由我们继续接管（不交还原版）\n",
									pType->ID, pUnit->GetHeight(), groundZ2);
							}
							else
							{
								st->Phase          = Ph_Idle;
								st->Speed          = 0.0;
								st->LandedCooldown = LandedCooldownFrames;
								FS_LOG("[FallingStars] RunwayTakeoff: [%s] 已压到最低可飞高度（高度=%d 地面=%d 目的地类型=%s）→ 交还引擎\n",
									pType->ID, pUnit->GetHeight(), groundZ2, DestKindOf(pUnit));
							}
							break;
						}

					if (++st->TouchdownFrames > TouchdownMaxFrames)
					{
						st->TouchdownFrames = 0;
						if (cfg->AlwaysControl)
						{
							// 全程接管：不认输，转贴地保持继续自己控
							st->Touchdown = false;
							st->Phase     = Ph_Hold;
							st->Speed     = vmcl;
							WriteSpeeds(loco, st->Speed);
							FS_LOG("[FallingStars] RunwayTakeoff: [%s] 触地段 %d 帧未到位 → 转【贴地保持】继续接管（不交还原版）\n",
								pType->ID, TouchdownMaxFrames);
						}
						else
						{
							st->Touchdown   = false;
							st->Surrendered = true;
							st->Pitch       = 0.0;
							FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! 触地段超过 %d 帧仍未接地 → 彻底交还原版\n",
								pType->ID, TouchdownMaxFrames);
						}
					}
					break;
				}

				if (st->Frames >= ApproachHoldFrames)
				{
					st->Frames = 0;

					// ★ 低空不"复飞"：引擎不会自己爬升，拉回巡航速度只是贴着地形平飞，
					//   爬不回进近该有的高度，只会一直卡在低空 → 直接进触地段把这一趟飞完。
					if (pUnit->GetHeight() <= groundZ2 + SafeCells * static_cast<int>(Unsorted::CellHeight))
					{
						st->Touchdown       = true;
						st->TouchdownFrames = 0;
						if (cfg->ForceLand)
							WrByte(loco, Off_IsLanding, 1);
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 进近超时但已低空（高度=%d 保命线=%d）→ 不复飞，直接触地\n",
							pType->ID, pUnit->GetHeight(),
							groundZ2 + SafeCells * static_cast<int>(Unsorted::CellHeight));
						break;
					}

					if (cfg->LoiterEnabled)
					{
						const CoordStruct me = pUnit->GetCoords();
						st->Phase        = Ph_Loiter;
						st->LoiterAngle  = 0.0;
						st->LoiterX      = me.X;
						st->LoiterY      = me.Y;
						st->LoiterPointX = 0;
						st->LoiterPointY = 0;
						st->Speed        = LoiterSpeedOf(cfg, vmcl, airb);
						WriteSpeeds(loco, st->Speed);
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 已降到 VMCL 但仍未落地 → 转入【盘旋】（RunwayTakeoffLoiter=yes 才走这条）\n",
							pType->ID);
					}
					else
					{
						// 复飞：拉回巡航速度、让引擎自己把高度拉回去，隔一会儿再重新进近
						// （真实里的 go-around）。没有冷却的话会在原地反复触发进近。
						st->Phase = Ph_Cruise;
						st->Speed = airb;
						st->ClimbLimiting = false;
						st->DescendAcc = 0.0;
						st->ApproachCooldown = ApproachCooldownFrames;
						WriteSpeeds(loco, st->Speed);
						FS_LOG("[FallingStars] RunwayTakeoff: [%s] 进近超时（%d 帧未落地）→ 复飞回巡航，"
							"%d 帧内不再进近\n",
							pType->ID, ApproachHoldFrames, ApproachCooldownFrames);
					}
				}
				break;
			}

			case Ph_Hold:
			{
				// ===================================================================
				// ★ 贴地保持（全程接管的稳态）
				//   触地到位后不再交还引擎（交还过一次就出事 —— 15:46 日志实证：
				//   "飞机没了"发生在交还之后、我们没写任何字段的那段时间里）。
				//   这里由我们一直维持：最低可飞高度 + VMCL，稳稳贴着地飞。
				// ===================================================================
				const CoordStruct meH = pUnit->GetCoords();
				const int groundZ = MapClass::Instance.GetCellFloorHeight(meH);
				const int floorZ  = groundZ + cfg->DescendMinCells * static_cast<int>(Unsorted::CellHeight);
				const int curH    = pUnit->GetHeight();

				// 高度：钉在 floorZ（高了降下来，低了顶上去，别让引擎把它按进地里）
				if (curH > floorZ)
				{
					const double rate = (cfg->DescendRate > 0.0) ? cfg->DescendRate : cfg->ClimbRate;
					st->DescendAcc += ((rate > 0.0) ? rate : 5.0)
						* static_cast<double>(Unsorted::CellHeight) / TicksPerSecond;
					const int whole = static_cast<int>(st->DescendAcc);
					if (whole > 0)
					{
						st->DescendAcc -= whole;
						int t = curH - whole;
						if (t < floorZ) t = floorZ;
						pUnit->SetHeight(static_cast<DWORD>(t));
					}
				}
				else if (curH < floorZ)
				{
					pUnit->SetHeight(static_cast<DWORD>(floorZ));
				}

				// 速度：保持 VMCL
				st->Speed = vmcl;
				WriteSpeeds(loco, st->Speed);

				// 真的落到地面上了（<= 地面+32）→ 认可落地，停下来交给引擎收尾
				if (curH <= groundZ + 32)
				{
					st->Phase          = Ph_Idle;
					st->Speed          = 0.0;
					st->Frames         = 0;
					st->LandedCooldown = LandedCooldownFrames;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 已真正落到地面（高度=%d 地面=%d）→ 停机\n",
						pType->ID, curH, groundZ);
					break;
				}

				// 玩家给了远处的新目标 → 重新起飞去那儿
				{
					CoordStruct dest {};
					if (FootClass* pFoot = abstract_cast<FootClass*>(pUnit))
					{
						if (pFoot->Destination)
							dest = pFoot->Destination->GetCoords();
					}
					if (!dest.X && !dest.Y)
						RdCoord(loco, Off_MovingDest, dest);
					const CoordStruct me2 = pUnit->GetCoords();
					if (dest.X || dest.Y)
					{
						const double ddx = static_cast<double>(dest.X - me2.X);
						const double ddy = static_cast<double>(dest.Y - me2.Y);
						st->DestDist = static_cast<int>(sqrt(ddx * ddx + ddy * ddy));
						if (st->DestDist > dst * 2)
						{
							st->Phase     = Ph_Cruise;
							st->Speed     = airb;
							st->Frames    = 0;
							st->ApproachAttempts = 0;
							st->Touchdown = false;
							FS_LOG("[FallingStars] RunwayTakeoff: [%s] 贴地保持中收到远处新目标（距 %d）→ 重新起飞\n",
								pType->ID, st->DestDist);
						}
					}
				}
				break;
			}

			case Ph_Loiter:
			{
				// ★ 停滞 = 盘旋：保持"能飞"的速度，绕圆心画圆，绝不把速度压到 0。
				st->Speed = LoiterSpeedOf(cfg, vmcl, airb);
				WriteSpeeds(loco, st->Speed);

				if (++st->Frames >= cfg->LoiterStep)
				{
					st->Frames = 0;
					st->LoiterAngle += LoiterAngleStep;
					const double r = static_cast<double>(cfg->LoiterRadius) * Unsorted::LeptonsPerCell;
					CoordStruct t {};
					t.X = st->LoiterX + static_cast<int>(cos(st->LoiterAngle) * r);
					t.Y = st->LoiterY + static_cast<int>(sin(st->LoiterAngle) * r);
					const CellStruct cs = CellClass::Coord2Cell(t);
					CellClass* pCell = MapClass::Instance.TryGetCellAt(cs);
					if (pCell)
					{
						pUnit->SetDestination(pCell, true);
						st->LoiterPointX = t.X;
						st->LoiterPointY = t.Y;
					}
				}

				// 落地了 → 交还原版
				if (landing)
				{
					st->Phase  = Ph_Idle;
					st->Speed  = 0.0;
					st->Frames = 0;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 盘旋中进入落地 → 交还引擎原版流程\n", pType->ID);
					break;
				}

				// 玩家/引擎给了新的（明显不同的）目标 → 退出盘旋，回到巡航
				CoordStruct md {};
				RdCoord(loco, Off_MovingDest, md);
				const double ddx = static_cast<double>(md.X - st->LoiterPointX);
				const double ddy = static_cast<double>(md.Y - st->LoiterPointY);
				const double farAway = 1.5 * Unsorted::LeptonsPerCell;
				if ((md.X || md.Y) && sqrt(ddx * ddx + ddy * ddy) > farAway)
				{
					st->Phase  = Ph_Cruise;
					st->Frames = 0;
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] 收到新目标 → 退出盘旋，回到巡航\n", pType->ID);
				}
				break;
			}

			default:
				break;
			}

			// ---- 每帧更新 VXL 姿态（俯仰）：起飞抬头 / 进近低头 ----
			UpdatePitch(st, cfg, st->Phase, st->Speed, vmcl);

			// ---- 遥测：每 60 帧一行（含待机相，便于实测标定/诊断）----
			if (++st->LogAt >= 60)
			{
				st->LogAt = 0;
				// 速度字段是【归一化】的（1.0 = 原版巡航），括号里折合成"绝对速度"便于对照
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 阶段=%s 速度=%.2f(≈%.1f) 目标=%.2f 实际=%.2f 俯仰=%.1f° 高度=%d 限高=%d 距目的地=%d 贴地=%d 移动指令=%d 起飞=%d 降落=%d\n",
					pType->ID, PhaseName(st->Phase),
					st->Speed, st->Speed * typeSpeed,
					RdDbl(loco, Off_TargetSpeed), RdDbl(loco, Off_CurrentSpeed),
					st->Pitch / Deg2Rad,
					pUnit->GetHeight(), st->ClimbLimiting ? 1 : 0, st->DestDist,
					IsNearGround(pUnit) ? 1 : 0,
					(RdByte(loco, Off_HasMoveOrder) != 0) ? 1 : 0,
					takingOff ? 1 : 0, landing ? 1 : 0);
			}
#endif
		}

		// -------------------------------------------------------------------
		// 类工厂：引擎 CoCreateInstance(我们的 CLSID) → 这里
		//   ★ 内部创建【引擎原生 Fly 运动对象】再转交，所以获得的对象与
		//     原版 Locomotor={Fly} 完全等价 —— 本步不引入任何行为差异。
		// -------------------------------------------------------------------
		class RunwayClassFactory final : public IClassFactory
		{
		public:
			// ---- IUnknown ----
			HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
			{
				if (!ppv)
					return E_POINTER;
				if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
				{
					*ppv = static_cast<IClassFactory*>(this);
					AddRef();
					return S_OK;
				}
				*ppv = nullptr;
				return E_NOINTERFACE;
			}

			ULONG __stdcall AddRef() override
			{
				return static_cast<ULONG>(InterlockedIncrement(&s_refCount));
			}

			ULONG __stdcall Release() override
			{
				const LONG v = InterlockedDecrement(&s_refCount);
				return static_cast<ULONG>(v < 0 ? 0 : v);
			}

			// ---- IClassFactory ----
			HRESULT __stdcall CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override
			{
				if (ppv)
					*ppv = nullptr;
				if (!ppv)
					return E_POINTER;
				if (pUnkOuter)
					return CLASS_E_NOAGGREGATION;   // 不支持聚合

				IUnknown* pInner = nullptr;
				const HRESULT hrCreate = CoCreateInstance(
					s_FlyClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown,
					reinterpret_cast<void**>(&pInner));
				if (FAILED(hrCreate) || !pInner)
				{
					FS_LOG("[FallingStars] RunwayTakeoff: !! 创建原生 Fly 运动对象失败 hr=0x%08X\n",
						static_cast<unsigned>(hrCreate));
					return FAILED(hrCreate) ? hrCreate : E_FAIL;
				}

				const HRESULT hr = pInner->QueryInterface(riid, ppv);
				pInner->Release();
				if (SUCCEEDED(hr))
				{
					++s_created;
					FS_LOG("[FallingStars] RunwayTakeoff: 引擎请求本运动类型 → 已交付原生 Fly 对象(第 %d 个)\n",
						s_created);

				}
				else
				{
					FS_LOG("[FallingStars] RunwayTakeoff: !! QueryInterface 失败 hr=0x%08X\n",
						static_cast<unsigned>(hr));
				}
				return hr;
			}

			HRESULT __stdcall LockServer(BOOL fLock) override
			{
				if (fLock)
					InterlockedIncrement(&s_refCount);
				else
					InterlockedDecrement(&s_refCount);
				return S_OK;
			}
		};

		static RunwayClassFactory s_factory;

		// -------------------------------------------------------------------
		// 注册（OnLoad 调用；远早于读图时的单位创建）
		// -------------------------------------------------------------------
		bool Init()
		{
#ifdef FS_NO_RUNWAYTAKEOFF
			// ★ 不含本功能的版本：不注册 CLSID、不做任何事（其余功能不受影响）
			FS_LOG("[FallingStars] RunwayTakeoff: 本版本未包含该功能（FS_NO_RUNWAYTAKEOFF），跳过 CLSID 注册\n");
			return false;
#else
			// ★ 幂等：本函数会在两处被调用 —— FallingStars.cpp 的"无条件注册"
			//   与模块 OnLoad。重复 CoRegisterClassObject 会返回 CO_E_OBJISREG，
			//   不提前返回的话会往日志里写一条假的"注册失败"，误导排查。
			if (s_registered)
				return true;

			// 游戏用 CoCreateInstance 说明 COM 已初始化；这里兜底初始化一次。
			// （RPC_E_CHANGED_MODE = 已被别的线程以另一种套间模式初始化 → 仍可继续）
			const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			(void)hrInit;

			const HRESULT hr = CoRegisterClassObject(
				s_OurClsid, static_cast<IClassFactory*>(&s_factory),
				CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &s_cookie);

			if (SUCCEEDED(hr))
			{
				s_registered = true;
				FS_LOG("[FallingStars] RunwayTakeoff: 新运动类型已注册 CLSID=%s (cookie=%u)\n",
					ClsidString, static_cast<unsigned>(s_cookie));
				FS_LOG("[FallingStars] RunwayTakeoff: 单位 rules 写法 → Locomotor=%s\n", ClsidString);
			}
			else
			{
				FS_LOG("[FallingStars] RunwayTakeoff: !! 注册失败 hr=0x%08X（该运动类型不可用）\n",
					static_cast<unsigned>(hr));
			}
			return s_registered;
#endif
		}

		// -------------------------------------------------------------------
		// 每类型参数（惰性解析 + 缓存；按 AircraftType 段 ID）
		// -------------------------------------------------------------------
		static std::map<std::string, TypeCfg> s_typeCfg;

		static double ReadDoubleKey(CCINIClass* pINI, const char* pId, const char* pKey, double def)
		{
			char buf[64] = { 0 };
			if (pINI->ReadString(pId, pKey, "", buf, sizeof(buf)) > 0 && buf[0])
			{
				FS::FpuRoundNearestGuard fpuGuard; // atof 走 strtod，需就近舍入
				return atof(buf);
			}
			return def;
		}

		const TypeCfg* GetTypeCfg(const char* pTypeId)
		{
			if (!pTypeId || !pTypeId[0])
				return nullptr;

			auto it = s_typeCfg.find(pTypeId);
			if (it != s_typeCfg.end())
				return it->second.Enabled ? &it->second : nullptr;

			CCINIClass* pRules = CCINIClass::INI_Rules ? CCINIClass::INI_Rules
				: &CCINIClass::INI_RA2MD;
			if (!pRules)
				return nullptr;

			TypeCfg cfg {};

			char buf[64] = { 0 };
			if (pRules->ReadString(pTypeId, Key_Enabled, "", buf, sizeof(buf)) > 0 && buf[0])
				cfg.Enabled = (_stricmp(buf, "yes") == 0
					|| _stricmp(buf, "true") == 0
					|| _stricmp(buf, "1") == 0);

			char lz[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_LoiterEnable, "", lz, sizeof(lz)) > 0 && lz[0])
				cfg.LoiterEnabled = (_stricmp(lz, "yes") == 0
					|| _stricmp(lz, "true") == 0
					|| _stricmp(lz, "1") == 0);

			int li = 0;
			if (pRules->ReadInteger(pTypeId, Key_LoiterRadius, li) && li > 0)
				cfg.LoiterRadius = (li > 40) ? 40 : li;
			if (pRules->ReadInteger(pTypeId, Key_LoiterSpeed, li) && li > 0)
				cfg.LoiterSpeed = (li > 100) ? 100 : ((li < 10) ? 10 : li);
			if (pRules->ReadInteger(pTypeId, Key_LoiterStep, li) && li > 0)
				cfg.LoiterStep = (li > 120) ? 120 : ((li < 4) ? 4 : li);

			cfg.Accel    = ReadDoubleKey(pRules, pTypeId, Key_Accel, 0.0);
			cfg.ClimbAccel = ReadDoubleKey(pRules, pTypeId, Key_ClimbAccel, 0.0);  // 0 = 沿用 Accel
			cfg.Vmcl     = ReadDoubleKey(pRules, pTypeId, Key_Vmcl, 0.0);
			cfg.Airborne = ReadDoubleKey(pRules, pTypeId, Key_Airborne, 0.0);

			const double cr = ReadDoubleKey(pRules, pTypeId, Key_ClimbRate, DefaultClimbRate);
			cfg.ClimbRate = (cr > 0.0) ? ((cr > 30.0) ? 30.0 : cr) : 0.0;   // 0 = 不管高度

			// 进近下降率（0 = 沿用 ClimbRate）；最低离地高度（格，默认 1，不允许降到 0）
			const double dr = ReadDoubleKey(pRules, pTypeId, Key_DescendRate, 0.0);
			cfg.DescendRate = (dr > 0.0) ? ((dr > 30.0) ? 30.0 : dr) : 0.0;

			// ---- 交还落地：够近够低时是否替引擎置位 IsLanding（默认 yes）----
			char fl[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_ForceLand, "", fl, sizeof(fl)) > 0 && fl[0])
				cfg.ForceLand = (_stricmp(fl, "yes") == 0
					|| _stricmp(fl, "true") == 0
					|| _stricmp(fl, "1") == 0);

			// ---- 全程接管（默认 yes）----
			char ac[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_AlwaysControl, "", ac, sizeof(ac)) > 0 && ac[0])
				cfg.AlwaysControl = (_stricmp(ac, "yes") == 0
					|| _stricmp(ac, "true") == 0
					|| _stricmp(ac, "1") == 0);

			// ---- 自动找机场（默认 yes）----
			char ad[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_AutoDock, "", ad, sizeof(ad)) > 0 && ad[0])
				cfg.AutoDock = (_stricmp(ad, "yes") == 0
					|| _stricmp(ad, "true") == 0
					|| _stricmp(ad, "1") == 0);

			int dh = 0;
			if (pRules->ReadInteger(pTypeId, Key_DescendMin, dh) && dh > 0)
				cfg.DescendMinCells = (dh > 10) ? 10 : dh;

			int fd = 0;
			if (pRules->ReadInteger(pTypeId, Key_FinalDrop, fd) && fd > 0)
				cfg.FinalDropCells = (fd > 30) ? 30 : fd;

			int td = 0;
			if (pRules->ReadInteger(pTypeId, Key_Touchdown, td) && td > 0)
				cfg.TouchdownCells = (td > 30) ? 30 : td;

			char dl[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_DropLen, "", dl, sizeof(dl)) > 0 && dl[0])
			{
				FS::FpuRoundNearestGuard fpuGuard; // atof 走 strtod，需就近舍入
				cfg.DropLength = (int)atof(dl);
			}

			// ---- 俯仰 ----
			char pz[32] = { 0 };
			if (pRules->ReadString(pTypeId, Key_PitchEnable, "", pz, sizeof(pz)) > 0 && pz[0])
				cfg.PitchEnabled = (_stricmp(pz, "yes") == 0
					|| _stricmp(pz, "true") == 0
					|| _stricmp(pz, "1") == 0);

			// （允许写负值：万一某个 VXL/HVA 的朝向相反，直接写负角度就能反转，不必改代码）
			const double up = ReadDoubleKey(pRules, pTypeId, Key_PitchUp, DefaultPitchUp);
			cfg.PitchUp = (up > 90.0) ? 90.0 : ((up < -90.0) ? -90.0 : up);

			const double dn = ReadDoubleKey(pRules, pTypeId, Key_PitchDown, DefaultPitchDown);
			cfg.PitchDown = (dn > 90.0) ? 90.0 : ((dn < -90.0) ? -90.0 : dn);

			const double rt = ReadDoubleKey(pRules, pTypeId, Key_PitchRate, DefaultPitchRate);
			cfg.PitchRate = (rt > 1.0) ? ((rt > 360.0) ? 360.0 : rt) : 1.0;

			s_typeCfg[pTypeId] = cfg;

			if (cfg.Enabled)
			{
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 已启用 加速度=%.2f 爬升加速度=%.2f 起飞速度=%.2f 最小速度(VMCL)=%.2f 减速距离=%d 格 盘旋=%s\n",
					pTypeId, cfg.Accel, (cfg.ClimbAccel > 0.0 ? cfg.ClimbAccel : cfg.Accel),
					cfg.Airborne, cfg.Vmcl, cfg.DropLength,
					cfg.LoiterEnabled ? "开" : "关（进近后直线降落）");
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 交还落地=%s（RunwayTakeoffForceLand：yes=够近够低时置位 IsLanding 并交还引擎）\n",
					pTypeId, cfg.ForceLand ? "置位 IsLanding" : "只交还、不置位");
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 俯仰=%s 抬头=%.1f° 低头=%.1f° 速率=%.1f°/秒 | 爬升率=%.2f 格/秒%s | 下降率=%.2f 格/秒 离地保底=%d 格\n",
					pTypeId, cfg.PitchEnabled ? "开" : "关",
					cfg.PitchUp, cfg.PitchDown, cfg.PitchRate,
					cfg.ClimbRate, (cfg.ClimbRate > 0.0) ? "" : "（0 = 不限高度，随引擎）",
					(cfg.DescendRate > 0.0 ? cfg.DescendRate : cfg.ClimbRate), cfg.DescendMinCells);
				FS_LOG("[FallingStars] RunwayTakeoff: [%s] 触地段起始距离=%d 格（进到这圈内直接放到地面，不再要求压到目标点正上方）\n",
					pTypeId, cfg.TouchdownCells);
				if (cfg.Accel <= 0.0 || cfg.Airborne <= 0.0)
				{
					FS_LOG("[FallingStars] RunwayTakeoff: [%s] !! Acceleration / AirborneFlightSpeed 未设置（"
						"本步尚未启用速度曲线，下一版会用到）\n", pTypeId);
				}
			}

			return cfg.Enabled ? &s_typeCfg[pTypeId] : nullptr;
		}

		// ===================================================================
		// ★ Jumpjet（直升机）路径 —— 摆脱"必须有机场才能降落"的限制
		//
		//   用户口径：起飞保留"跑道滑跑加速"；落地要像直升机（千里马 SHAD）那样
		//   悬停 + 垂直下降 + 原地落地，不依赖机场。
		//   SHAD 的配置（rulesmo.ini 实证）：JumpJet=yes / Landable=yes /
		//   Locomotor={92612C46-F71F-11d1-AC9F-006008055BB5}(Jumpjet) /
		//   JumpjetSpeed=40 JumpjetClimb=16 JumpjetCrash=40 JumpJetAccel=12
		//   JumpjetTurnRate=6 JumpjetHeight=500 ROT=6 SpeedType=Hover
		//
		//   本轮【只读遥测】：一个字段都不写，先把量纲和状态机摸清，
		//   下一轮再实现 滑跑/爬升/下滑道/落地。
		// ===================================================================
		namespace Jumpjet
		{
			// ---- 字段偏移（相对 ILocomotion* = 对象基址 + 4）----
			// 推导：YRpp 的 JumpjetLocomotionClass 布局 + static_assert(sizeof == 0x98)
			//       反汇编核验：Jumpjet::Process(0x54AEC0) 里 `[esi+0x4c]` 与 5/6 比较
			//                  = 判断 State 是否为 Crashing(5)/Unknown(6) ✓
			enum Off
			{
				J_TurnRate       = 0x18,   // int
				J_Speed          = 0x1C,   // int
				J_Climb          = 0x20,   // float
				J_Crash          = 0x24,   // float
				J_Height         = 0x28,   // int   巡航高度（JumpjetHeight）
				J_Accel          = 0x2C,   // float
				J_Wobbles        = 0x30,   // float
				J_Deviation      = 0x34,   // int
				J_NoWobbles      = 0x38,   // bool
				J_DestCoords     = 0x3C,   // CoordStruct(12)
				J_IsMoving       = 0x48,   // bool
				J_State          = 0x4C,   // int  0接地 1上升 2悬停 3巡航 4下降 5坠毁 6未知
				J_Facing         = 0x50,   // FacingClass
				J_CurrentSpeed   = 0x6C,   // double
				J_MaxSpeed       = 0x74,   // double
				J_CurrentHeight  = 0x7C,   // int
				J_CurrentWobbles = 0x84,   // double
				J_DestReached    = 0x8C,   // bool
				J_Piggybackee    = 0x90,   // ILocomotion*
			};

			static const char* StateName(int s)
			{
				switch (s)
				{
				case 0: return "接地";
				case 1: return "上升";
				case 2: return "悬停";
				case 3: return "巡航";
				case 4: return "下降";
				case 5: return "坠毁";
				case 6: return "未知";
				default: return "?";
				}
			}

			// ---- 只读遥测：每 30 帧一行，把量纲全打出来 ----
			struct Probe
			{
				DWORD UnitId = 0;
				int   LogAt  = 0;
			};
			static std::vector<Probe> s_probe;

			static Probe* FindProbe(DWORD id)
			{
				for (Probe& p : s_probe)
					if (p.UnitId == id)
						return &p;
				s_probe.push_back(Probe{});
				s_probe.back().UnitId = id;
				return &s_probe.back();
			}

			void OnProcess(void* loco)
			{
#ifdef FS_NO_RUNWAYTAKEOFF
				(void)loco;
				return;                 // ★ 不含本功能的版本：纯遥测也不做
#else
				if (!loco)
					return;
				TechnoClass* pUnit = static_cast<TechnoClass*>(RdPtr(loco, Off_HostUnit));
				if (!pUnit)
					return;
				TechnoTypeClass* pType = pUnit->GetTechnoType();
				if (!pType || !pType->ID[0])
					return;
				if (!GetTypeCfg(pType->ID))           // 只关心配了 RunwayTakeoff 的机型
					return;

				Probe* pr = FindProbe(pUnit->UniqueID);
				if (++pr->LogAt < 30)
					return;
				pr->LogAt = 0;

				CoordStruct dest {};
				RdCoord(loco, J_DestCoords, dest);
				FS_LOG("[FallingStars] Jumpjet: [%s] 状态=%s 当前速度=%.3f 最大速度=%.3f "
					"当前高度=%d 巡航高度=%d 配置高度=%d 加速度=%.3f 爬升=%.3f "
					"TypeSpeed=%d 到位=%d 在动=%d 目标=(%d,%d,%d)\n",
					pType->ID,
					StateName(RdInt(loco, J_State)),
					RdDbl(loco, J_CurrentSpeed), RdDbl(loco, J_MaxSpeed),
					RdInt(loco, J_CurrentHeight), RdInt(loco, J_Height),
					pUnit->GetHeight(),
					RdFloat(loco, J_Accel), RdFloat(loco, J_Climb),
					pType->Speed,
					RdByte(loco, J_DestReached) ? 1 : 0,
					RdByte(loco, J_IsMoving) ? 1 : 0,
					dest.X, dest.Y, dest.Z);
#endif
			}

			void ClearProbes() { s_probe.clear(); }
		}

		void ClearAll()
		{
			s_typeCfg.clear();
			s_flight.clear();     // 场景切换：丢弃各单位飞行状态（单位已不存在）
			Jumpjet::ClearProbes();
		}

		void LoadFromINI(CCINIClass* pINI)
		{
			(void)pINI;
			FS_LOG("[FallingStars] RunwayTakeoff: 场景加载（新运动类型注册状态=%s，CLSID=%s）\n",
				s_registered ? "OK" : "失败", ClsidString);
			FS_LOG("[FallingStars] RunwayTakeoff: 已挂钩 Fly::Process(移动之后 @0x%X) —— 配了 RunwayTakeoff 的机型会走 滑跑/加速/进近/盘旋\n",
				static_cast<unsigned>(HookAddr_ProcessPost));
		}
	}
}

// ---------------------------------------------------------------------------
// 模块自注册：OnLoad 时注册 CLSID（此时离读图/建单位还早）
// ---------------------------------------------------------------------------
class RunwayTakeoffModule final : public FS::IModule
{
public:
	static RunwayTakeoffModule& Instance()
	{
		static RunwayTakeoffModule instance;
		return instance;
	}

	const char* Name() const override { return "RunwayTakeoff"; }

	void OnLoad() override
	{
		FS::RunwayTakeoff::Init();
	}

	// 每类型参数缓存（含 SHP/色盘指针）跨场景失效；随后从地图 INI 重读。
	void OnScenarioClear() override
	{
		FS::RunwayTakeoff::ClearAll();
	}

	void OnScenarioLoad(CCINIClass* pINI) override
	{
		FS::RunwayTakeoff::LoadFromINI(pINI);
	}
};

REGISTER_MODULE(RunwayTakeoffModule)

// ---------------------------------------------------------------------------
// Jumpjet::Process（0x54AEC0）的公共尾 —— 本帧逻辑算完之后。
//
// 挂钩点 0x54B16C，覆盖 9 字节 = 整整两条指令：
//   8B 4E 08                mov ecx,[esi+8]
//   8A 81 90 00 00 00       mov al,byte ptr [ecx+0x90]
// 接续点 0x54B175 = `test al,al`（只依赖 AL 与 ecx 后续使用）。
// ★ 与 Fly 那条钩子的教训一致：挂钩尺寸必须 >= 跳板 5 字节，且必须正好覆盖整条指令，
//   被覆盖的指令要在钩子里【忠实复现】。
// ★ 本轮这个函数【只读】：一个字段都不写，纯遥测。
// ---------------------------------------------------------------------------
#ifndef FS_NO_RUNWAYTAKEOFF
DEFINE_HOOK(0x54B16C, RunwayTakeoff_JumpjetPost, 0x9)
{
	void* pLoco = reinterpret_cast<void*>(R->ESI());
	if (pLoco)
		FS::RunwayTakeoff::Jumpjet::OnProcess(pLoco);

	// 复现被覆盖的两条指令
	void* pHost = FS::RunwayTakeoff::RdPtr(pLoco, FS::RunwayTakeoff::Off_HostUnit);
	DWORD al = 0;
	if (pHost)
		al = FS::RunwayTakeoff::RdByte(pHost, 0x90) & 0xFFu;
	R->ECX(reinterpret_cast<DWORD>(pHost));
	R->EAX((R->EAX() & 0xFFFFFF00u) | al);
	return 0x54B175;
}
#endif   // !FS_NO_RUNWAYTAKEOFF

// ---------------------------------------------------------------------------
// 挂钩点：Fly::Process 内部「移动之后」的位置（0x4CCBC4）。
//
// 为什么挂这里而不是改 vtable：
//   · 所有 Fly 飞机共用引擎那份 Process / vtable，改 vtable 会波及全部飞机，
//     而且引擎（以及 YRpp 的 locomotion_cast）会用 vtable 地址判断运动类型身份，
//     换掉 vtable 有被判定成"不是 Fly"的风险 → 已弃用。
//   · 挂在这个点：esi 仍是 ILocomotion*，本帧的位移/高度已由引擎算完，
//     我们在这里写速度与高度最稳（写入立即生效于渲染，速度从下一帧起作用）。
//
// ★ 挂钩尺寸必须 >= 跳板的 5 字节 jmp，而且必须正好覆盖"整条指令"：
//   0x4CCBC4 起 6 字节 = `8b 06`(mov eax,[esi]) + `56`(push esi) + `ff 50 60`(call [eax+0x60])。
//   （血的教训：一开始写 size=0x2 只声明覆盖 2 字节，跳板却写了 5 字节 →
//     把后面的 `push esi; call [eax+0x60]` 覆盖成垃圾 → 执行时跳飞、EIP=0 崩溃。）
//   所以这里取 size=0x6，并在处理完【忠实复现这 3 条指令】，再跳到 0x4CCBCA。
//   接续点 0x4CCBCA 是 `test al,al`（只依赖 AL），所以复现时只需保证 AL 正确。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x4CCBC4, RunwayTakeoff_ProcessPost, 0x6)
{
	void* pLoco = reinterpret_cast<void*>(R->ESI());
	if (pLoco)
	{
		FS::RunwayTakeoff::OnLocoProcess(pLoco);

		// 复现 `mov eax,[esi]; push esi; call [eax+0x60]`：
		//   [esi] = ILocomotion 的 vtable，[+0x60] = 第 24 槽 = ILocomotion::Is_Powered，
		//   其 ABI 已反汇编确认 = __stdcall 且 this 作第一个栈参数
		//   （0x4CFD90: mov eax,[esp+4]; push eax; call 0x55A930; ret 4）。
		void** vtbl = *reinterpret_cast<void***>(pLoco);
		typedef bool (__stdcall *LocoSlotFn)(void*);
		const bool ret = reinterpret_cast<LocoSlotFn>(vtbl[24])(pLoco);

		// 只影响 AL（下一句就是 `test al,al`）
		R->EAX((R->EAX() & 0xFFFFFF00u) | (ret ? 1u : 0u));
	}
	return 0x4CCBCA;
}

// ---------------------------------------------------------------------------
// 挂钩点：Fly::Draw_Matrix 内部读「引擎自己的俯仰角」的那条指令 0x4CF6AD（size=0x6）
//
// ── Draw_Matrix 的相关片段（逐字节反汇编实测）────────────────────────────
//   004CF6A0  mov ecx,[esi+8]              ecx = 宿主单位（esi 全程 = ILocomotion* this）
//   004CF6A3  mov al,byte ptr [ecx+0x425]
//   004CF6A9  test al,al
//   004CF6AB  je  0x4CF71E                 不满足条件的帧会跳过下面这段（那种帧本就不转俯仰）
//   004CF6AD  mov eax,dword ptr [ecx+0x328]   ◀═══ 我们挂这条（6 字节，正好一条完整指令）
//   004CF6B3  lea ecx,[esp+8]              this = 本地 Matrix3D 缓冲
//   004CF6B7  push eax                     角度参数
//   004CF6B8  call 0x5AEF60                = Matrix3D::RotateX  ← 俯仰就在这里施加
//   004CF6BD  mov ecx,[esi+8]
//
// ★★ 关键：绕【同一根轴】旋转是可交换的 —— 先转 a 再转 b 完全等价于转 (a+b)。
//    所以根本不用去碰那个 Matrix3D 出参，只要把 eax 里的角度加上我们的值，
//    引擎自己那句 RotateX 就会一并把它转上去。
//
// ★ 好处：一个字节的栈都不用读。第一版挂 0x4CF80D 去改出参矩阵时，
//   R->Stack(0x3C) 取到的 this 是垃圾值 0x3FFF，当场崩在 RdPtr 的 memcpy。
//   ⇒ 教训（见 Body.cpp 里的注释块）：别在函数中间用「相对 esp 的偏移」取参数。
// ★ this 直接取 esi：和已经跑通的 Process 钩子（0x4CCBC4）是同一个来源，实测可靠。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x4CF6AD, RunwayTakeoff_DrawMatrixPitch, 0x6)
{
	// 复现被覆盖的 `mov eax,[ecx+0x328]`：ecx 此刻 = [esi+8] = 宿主单位
	void* pLoco = reinterpret_cast<void*>(R->ESI());
	void* pUnit = (pLoco && reinterpret_cast<DWORD>(pLoco) > 0x10000u)
		? FS::RunwayTakeoff::HostUnitOf(pLoco)
		: nullptr;

	// ★ 取不到宿主单位时【绝不能】把 eax 交出去 —— 那是错的角度，RotateX 会把体素转歪。
	//   宁可整帧不施加俯仰（跳到 call 之后），也不能给引擎一个来历不明的角度。
	if (!pUnit || reinterpret_cast<DWORD>(pUnit) <= 0x10000u)
		return 0x4CF6BD;

	float base = 0.0f;
	memcpy(&base, static_cast<char*>(pUnit) + 0x328, sizeof(base));

	DWORD outBits = 0;
	const double add = FS::RunwayTakeoff::PitchRadFor(pLoco, pUnit);
	if (add > 0.0002 || add < -0.0002)
	{
		const float sum = base + static_cast<float>(add);
		memcpy(&outBits, &sum, sizeof(outBits));
	}
	else
	{
		memcpy(&outBits, &base, sizeof(outBits));   // 未配置的机型：忠实还原原值，零影响
	}

	R->EAX(outBits);
	return 0x4CF6B3;   // 继续 lea ecx,[esp+8]; push eax; call RotateX
}
