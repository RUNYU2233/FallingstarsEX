#pragma once

// ⚠️ 引入本头文件前必须先 #include <windows.h> 并 #undef DrawText（同其它模块）。

#include <YRpp.h>

// ===========================================================================
// RunwayTakeoff —— 新的【运动类型（Locomotor）】：跑道起飞
//
// ── 为什么可以新增运动类型（已用反汇编确认） ────────────────────────────
//   1) 引擎创建运动对象的入口是 LocomotionClass::CreateInstance(@0x41C250)，
//      它内部 `call dword ptr [0x7E15FC]` —— 该 IAT 槽 = ole32!CoCreateInstance。
//      也就是说运动类型走的是【标准 COM 的 CLSID 解析】。
//   2) 原版 11 个运动类型的 CLSID 就在 .rdata 0x7E9A30 起（Drive/Hover/Tunnel/
//      Walk/Droppod/Fly/Teleport/Mech/Ship/Jumpjet/Rocket），Fly = 
//      {4A582746-9839-11D1-B709-00A024DDAFD1}。
//   3) 因此只要我们在本进程里用 CoRegisterClassObject 注册自己的 CLSID，
//      地图/规则里写 Locomotor={我们自己的 GUID} 就能被引擎解析并使用。
//
// ── 注入点（Fly 运动类的 ILocomotion vtable @0x7E89F4，已逐槽确认） ──────
//   [ 3] 0x4CCA20  Link_To_Object   ← 可拿到宿主单位
//   [ 9] 0x4CF610  Draw_Matrix      ← 返回 Matrix3D：VXL 前端抬/降（俯仰）注入点
//   [16] 0x4CCB40  Process          ← 每帧逻辑：加速/巡航/进近/落地 速度曲线注入点
//   宿主单位指针 = [locomotor + 8]（Process 开头 `mov ecx,[esi+8]` 即宿主 TechnoClass）
//   引擎自身的速度字段：double @ [locomotor + 0x3C]（Process 开头与 1.0 比较的那个）
//
// ── 本版（第 1 步）范围 ────────────────────────────────────────────────
//   第 1 步（已完成）：注册新 CLSID + 解析单位词条（行为零变化）。
//   第 2 步（本版）：接入【速度曲线 + 地面滑跑】——
//     · 给本模块创建的运动对象单独装一份 vtable 拷贝，只替换 [16] Process，
//       其他飞机用引擎共享 vtable，完全不受影响；
//     · 状态机：滑跑（压住高度、速度 0→VMCL）→ 爬升（→AirborneFlightSpeed）
//       → 巡航 → 进近（距目标 <= DropLength 格时反向减速，最低 VMCL）→ 落地交还原版；
//     · 只写运动对象的 TargetSpeed(+0x3C)/CurrentSpeed(+0x44)，滑跑时另用
//       ObjectClass::SetHeight 压住高度；带读值合理性校验（异常则彻底不写）。
//   俯仰（VXL 前端抬/低）在下一步接入（注入点 = vtable[9] Draw_Matrix）。
//
// ── 单位 rules 写法 ───────────────────────────────────────────────────
// ── ★ 量纲陷阱（踩过一次，改代码前务必看）─────────────────────────────
//   引擎的 TargetSpeed(+0x3C)/CurrentSpeed(+0x44) 是【归一化速度】：1.0 = 该机型
//   Speed= 的巡航速度。我们内部全程用归一化量纲，因此任何 clamp / 比较 / 写入
//   都必须用 `cfg->Xxx / Speed` 之后的归一化值，**绝不能**直接写 cfg->Vmcl 这类
//   绝对速度（写下去 = 放大 Speed 倍 → "达到阈值就窜出去"）。
//
// ── 进近行为（默认）───────────────────────────────────────────────────
//   距目标 <= DropLength 格 → 反向减速到 VMCL → 【保持 VMCL 直线飞到落点降落】。
//   不再绕圈；久降不下（10 秒）则"复飞"回巡航重新进近。
//   只有显式写 RunwayTakeoffLoiter=yes 才恢复盘旋行为。
//
// ── 单位 rules 写法 ───────────────────────────────────────────────────
//   [BPLN]                      ; 任意 AircraftType
//   Locomotor={4A58274F-9839-11D1-B709-00A024DDAFD1}   ; ← 新的“跑道起飞”运动类型
//   RunwayTakeoff=yes           ; 也可只写词条（留原版 Fly 运动类型）走同一套逻辑
//   Acceleration=12             ; 加速度（速度单位/秒，与 Speed= 同量纲）
//   VMCL=30                     ; 起飞与落地的最小速度
//   AirborneFlightSpeed=120     ; 起飞速度（达到后停止加速）
//   DropLength=10               ; 距目标多少格开始反向减速（进近）
// ===========================================================================

// ===========================================================================
// ★ 编译开关 FS_NO_RUNWAYTAKEOFF
//   定义了这个宏 ⇒ 本模块【整个不参与】：不注册 CLSID、不挂任何钩子、
//   不写任何字段（Init/OnLocoProcess/Jumpjet::OnProcess 全部直接返回）。
//   用于出一个"不含跑道起飞功能"的版本（其余功能照常）。
//   ⚠ 前提：rules 里不能有单位还引用我们的自定义 Locomotor CLSID
//   {4A58274F-...}，否则引擎 CoCreateInstance 失败会崩（已确认当前只在注释里出现）。
// ===========================================================================

namespace FS
{
	namespace RunwayTakeoff
	{
		/// <summary>新运动类型的 CLSID 字符串（提示用；实际比较用下面的 GUID 常量）。
		/// 沿用 YR 家族 GUID 段，取原版未占用的 0x4F 号。</summary>
		static constexpr const char* ClsidString = "{4A58274F-9839-11D1-B709-00A024DDAFD1}";

		/// <summary>本模块词条名（写在 AircraftType 段）。</summary>
		static constexpr const char* Key_Enabled   = "RunwayTakeoff";
		/// <summary>俯仰（VXL 前端抬起/低下）参数：总开关 / 抬头角 / 低头角（度）/ 转动速率（度每秒）。</summary>
		static constexpr const char* Key_PitchEnable = "RunwayTakeoffPitch";
		static constexpr const char* Key_PitchUp     = "RunwayTakeoffPitchUp";
		static constexpr const char* Key_PitchDown   = "RunwayTakeoffPitchDown";
		static constexpr const char* Key_PitchRate   = "RunwayTakeoffPitchRate";
		/// <summary>盘旋总开关：默认【关】—— 进近到目标后是"直线降落"，不再绕圈。
		/// 只有显式写 RunwayTakeoffLoiter=yes 才会在久降不下时转盘旋。</summary>
		static constexpr const char* Key_LoiterEnable = "RunwayTakeoffLoiter";
		/// <summary>盘旋调参（都可选，不写用默认）：半径（格）/ 盘旋速度（巡航的百分比）/ 换圆周点的间隔帧。</summary>
		static constexpr const char* Key_LoiterRadius = "RunwayTakeoffLoiterRadius";
		static constexpr const char* Key_LoiterSpeed  = "RunwayTakeoffLoiterSpeed";
		static constexpr const char* Key_LoiterStep   = "RunwayTakeoffLoiterStep";
		static constexpr const char* Key_Accel     = "Acceleration";
		/// <summary>爬升阶段【水平】加速度（不写沿用 Acceleration）。想让速度涨得更快、高度却慢慢爬，就把它调大。</summary>
		static constexpr const char* Key_ClimbAccel = "ClimbAcceleration";
		/// <summary>垂直爬升率（格/秒）—— 速度与高度由此解耦：速度可以猛涨，高度按这个速率匀速爬。</summary>
		static constexpr const char* Key_ClimbRate = "RunwayTakeoffClimbRate";
		/// <summary>进近下降率（格/秒）；不写就沿用 ClimbRate。引擎不会自己降高度，这必须由我们来做。</summary>
		static constexpr const char* Key_DescendRate = "RunwayTakeoffDescendRate";
		/// <summary>进近时保持的最低离地高度（格，默认 1）；不降到地面，避免贴地即坠毁。</summary>
		static constexpr const char* Key_DescendMin = "RunwayTakeoffDescendHeight";
		/// <summary>进近"最后减速距离"（格，默认 2）：距离目标还大于它时保持较高速度冲进去，
		/// 只有进了这一小段才减到 VMCL。太早减速会让低速转弯半径大于剩余距离 → 绕圈到不了目标。</summary>
		static constexpr const char* Key_FinalDrop = "RunwayTakeoffFinalDrop";
		/// <summary>★ 交还落地开关（默认 yes）：飞机压到最低离地高度且足够接近目标后，
		/// 我们替引擎把运动对象的 IsLanding(+0x4D) 置位，然后彻底交还控制权。
		/// 反汇编实证：引擎只在"起降升降"（IsElevating）期间改高度，平时高度纹丝不动；
		/// 而 IsLanding 由外部（AircraftClass）置位、Fly 自己从不写它 ⇒
		/// 若只"降到最低高度然后等"，引擎永远不会落地 ⇒ 一直盘旋 + 复飞死循环。
		/// 写成 no 则只交还控制权、不置位（退回"等引擎自己落地"的旧行为）。</summary>
		static constexpr const char* Key_ForceLand = "RunwayTakeoffForceLand";
		/// <summary>触地段起始距离（格，默认 3）：进到这一圈内就不再要求"正好压到目标点"，
		/// 直接把高度一路放到地面（固定翼有转弯半径，永远压不到点上，这是"盘旋"的病根）。</summary>
		static constexpr const char* Key_Touchdown = "RunwayTakeoffTouchdown";
		/// <summary>★ 全程接管（默认 yes）：一次接管后【永不交还原版引擎】。
		///   实证：15:46 那次"飞机没了"发生在交还之后（那段时间我们一个字段都没写），
		///   所以按用户要求改成全程自己控：触地到位后进入"贴地保持"，不再交还。
		///   写成 no 才恢复"到位即交还引擎"的旧行为。</summary>
		static constexpr const char* Key_AlwaysControl = "RunwayTakeoffAlwaysControl";
		/// <summary>★ 自动找机场（默认 yes）：到位后若飞机没有停靠点，就近找一座
		/// Helipad=yes 的己方建筑（机场）把目的地指过去，交给引擎原生停靠落地。
		/// YR 的飞机没有停靠点就永远不会落地（这是"不降落"的底层原因）。</summary>
		static constexpr const char* Key_AutoDock = "RunwayTakeoffAutoDock";
		static constexpr const char* Key_Vmcl      = "VMCL";
		static constexpr const char* Key_Airborne  = "AirborneFlightSpeed";
		static constexpr const char* Key_DropLen   = "DropLength";

		/// <summary>OnLoad：注册新运动类型的 COM 类对象。返回是否注册成功。</summary>
		bool Init();

		/// <summary>读取地图/规则 INI（目前只读全局开关与打印提示）。</summary>
		void LoadFromINI(CCINIClass* pINI);

		/// <summary>场景切换时清空缓存的每类型配置。</summary>
		void ClearAll();

		/// <summary>挂钩 Fly::Process（移动之后）每帧回调：pLoco = ILocomotion*。
		/// 内部按"单位类型是否配了 RunwayTakeoff"过滤，未配置的类型原样放行。</summary>
		void OnLocoProcess(void* pLoco);

		/// <summary>挂钩 Fly::Draw_Matrix 里「读引擎自己的俯仰角」的那条指令
		/// (0x4CF6AD `mov eax,[ecx+0x328]`)：返回本帧要【叠加】的角度（弧度），0 = 不介入。
		/// ★ 绕同一根轴的旋转可交换 ⇒ 把它加到引擎的角度上，等价于再转一次 RotateX。</summary>
		double PitchRadFor(void* pLoco, void* pUnitRaw);

		/// <summary>给钩子（写在 namespace 外）用的小助手：取运动对象的宿主单位指针。</summary>
		void* HostUnitOf(void* pLoco);

		/// <summary>本模块是否已成功注册 CLSID（供日志/诊断）。</summary>
		bool IsRegistered();

		/// <summary>按类型 ID 取（并惰性解析）跑道起飞参数；未配置则返回 nullptr。</summary>
		// 盘旋默认值
		static constexpr int DefaultLoiterRadius = 4;    // 半径（格）
		static constexpr int DefaultLoiterSpeed  = 50;   // 盘旋速度 = 巡航的 50%
		static constexpr int DefaultLoiterStep   = 18;   // 每 18 帧推进一个圆周点
		// 俯仰默认值（单位：度；正 = 抬头）
		static constexpr double DefaultPitchUp   = 18.0; // 爬升抬头
		static constexpr double DefaultPitchDown = 12.0; // 进近低头
		static constexpr double DefaultPitchRate = 45.0; // 姿态变化速率（度/秒）
		static constexpr double DefaultClimbRate = 2.5;  // 垂直爬升率（格/秒）

		struct TypeCfg
		{
			bool   Enabled = false;      // RunwayTakeoff=yes
			bool   LoiterEnabled = false; // RunwayTakeoffLoiter=yes（默认关：进近后直线降落）
			int    LoiterRadius = DefaultLoiterRadius; // 盘旋半径（格）
			int    LoiterSpeed  = DefaultLoiterSpeed;  // 盘旋速度（巡航百分比）
			int    LoiterStep   = DefaultLoiterStep;   // 换圆周点的间隔帧
			double Accel = 0.0;          // 加速度（速度单位/秒）
			double ClimbAccel = 0.0;     // 爬升阶段水平加速度（0 → 沿用 Accel）
			double ClimbRate = DefaultClimbRate; // 垂直爬升率（格/秒）
			double DescendRate = 0.0;    // 进近下降率（格/秒）；0 → 沿用 ClimbRate
			int    DescendMinCells = 1;  // 进近时保持的最低离地高度（格）
			int    FinalDropCells = 2;   // 最后减速距离（格）：进了这一小段才减到 VMCL
			int    TouchdownCells = 3;   // 触地段起始距离（格）：进到这圈内就直接放到地面
			bool   ForceLand = true;     // 交还落地时替引擎置位 IsLanding（RunwayTakeoffForceLand=no 可关）
			bool   AlwaysControl = true; // ★ 全程接管：永不交还原版（RunwayTakeoffAlwaysControl=no 可关）
			bool   AutoDock = true;      // ★ 到位后自动找机场并交给引擎停靠落地
			double Vmcl = 0.0;           // 最小速度（起飞/落地）
			double Airborne = 0.0;       // 起飞速度
			int    DropLength = 8;       // 距目标多少格开始减速
			bool   FromClsid = false;    // 该类型是否直接用了我们的 Locomotor
			// ---- 俯仰 ----
			bool   PitchEnabled = true;          // RunwayTakeoffPitch=no 可整个关掉
			double PitchUp   = DefaultPitchUp;   // 抬头上限（度）
			double PitchDown = DefaultPitchDown; // 低头上限（度）
			double PitchRate = DefaultPitchRate; // 姿态变化速率（度/秒）
		};
		const TypeCfg* GetTypeCfg(const char* pTypeId);
	}
}
