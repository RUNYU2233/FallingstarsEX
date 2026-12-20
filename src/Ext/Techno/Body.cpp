// BattleFlag（战旗 / 所属方占领）—— 实现
//
// 说明：本模块不新增任何游戏内 hook —— 逻辑与绘制都挂在现有的共享渲染点
//       （GScreenClass::Render 内 0x4F4583，由 UnitCounter/Body.cpp 转发调用
//        FS::BattleFlag::OnFrame()），与 Counter / Subtitle / Panel 等模块一致。
//
// 用到的引擎接口（均来自 YRpp，且为 Phobos 已在使用的接口）：
//   ObjectClass::GetCoords() / TechnoClass::Owner / FootClass::Array(0x8B3DC0)
//   TechnoClass::SetOwningHouse(HouseClass*, bool)  ← 虚函数，走 vtable
//   FileSystem::LoadSHPFile(const char*)            ← 共享 SHP，禁止释放
//   TacticalClass::Instance->CoordsToClient(CoordStruct) → {Point2D, visible}
//   DSurface::Composite->DrawSHP(...) / DSurface::ViewBounds / FileSystem::PALETTE_PAL

#include "Body.h"

#include <Core/Logging.h>
#include <Core/Macro.h>   // DEFINE_HOOK / R（寄存器访问）
#include <Core/FPUGuard.h> // 浮点解析前强制就近舍入，避免 Debug CRT strtox 断言
#include <Core/INIHelpers.h>  // FS::INI::Read*Any（Rules → RA2MD 两级查找）
#include <Core/DrawHelpers.h> // FS::Draw::Rgb565 / SmoothStep / ClampInt

// 空投增援所需（YRpp 显式包含，避免依赖传递包含）
#include <MapClass.h>       // MapClass::Instance（TryGetCellAt / NearByLocation / GetCellFloorHeight）
#include <CellClass.h>      // CellClass::Coord2Cell / GetCoordsWithBridge
#include <UnitTypeClass.h>  // UnitTypeClass::Find / CreateObject
#include <AircraftTypeClass.h> // AircraftTypeClass::Find / CreateObject（运输机）
#include <AircraftClass.h>     // AircraftClass（生成运输机实例）
#include <HouseClass.h>     // HouseClass
#include <ObjectClass.h>    // ObjectClass::SpawnParachuted

#include <vector>
#include <string>
#include <string.h>
#include <math.h>     // cosf / sinf
#include <Core/Module.h>

namespace FS
{
	namespace BattleFlag
	{
		namespace
		{
			// -------------------------------------------------------------------
			// 单位类型配置（按 TechnoTypeClass* 缓存）
			// -------------------------------------------------------------------

			struct TypeCfg
			{
				TechnoTypeClass* Type = nullptr;
				bool Enabled = false;
				int  Range = DefaultRange;
				int  Strength = 0;
				int  Time = DefaultTime;
				int  Offset = DefaultOffset;
				char ShpName[64] = { 0 };
				SHPStruct* SHP = nullptr;   // 惰性解析；共享对象，不释放
				char PalName[64] = { 0 };   // BattleFlagPal（默认 palette）
				ConvertClass* Pal = nullptr; // 底条色盘；默认 FileSystem::PALETTE_PAL
				int  CircleMode = DefaultCircle;      // 范围指示圈显示时机
				int  CircleView = DefaultCircleView;  // 范围指示圈可见方
				bool EnemyOnly = true;                // 只有敌对时才触发占领
				bool CircleFixed = false;             // 指示圈颜色是否被 INI 固定
				ColorStruct CircleColor { 255, 255, 255 }; // 指示圈固定颜色
				int  FillStyle = DefaultFillStyle;    // 进度条填充方式
				int  FillInset = DefaultFillInset;    // 纯色填充的内缩像素
				int  FillIndex = DefaultFillIndex;    // 要重着色的调色板索引
				int  FillNative = -1;                 // 上述索引在色盘里的原生颜色（-1 = 取不到）
				bool BarWhenOwned = true;             // 已有所属方时是否整条显示其颜色
				bool CaptureFade = true;              // 占领非中立建筑时进度条【褪色→缓冲→上色】
				int  CaptureFadePercent = DefaultCaptureFadePercent;   // 旧色褪完的进度%
				double CaptureBufferTime = DefaultCaptureBufferTime;   // 褪完后的灰色缓冲期（秒）
				bool KeepProgress = true;            // 占领方中途离开时是否保留进度（停滞）
				double RewindRate = DefaultRewindRate; // 换人后进度倒带回退速度（倍率）
				// ---- 新增词条 ----
				bool AllensAttack = false;            // 友方占领许可：盟友也能接管
				int  AmountLimited = DefaultAmountLimited; // 领先第二名多少单位才允许占领
				bool Reinforcement = false;           // 占领后是否空投增援
				int  ReinforceCount = DefaultReinforceCount; // 空投数量（默认 1）
				char ReinforceTypeName[64] = { 0 };    // BattleFlagReinforcementType（单位 ID）
				UnitTypeClass* ReinforceUnit = nullptr; // 解析后的增援单位类型（惰性解析）
			bool ReinforceWarned = false;           // "增援单位找不到"只记一次日志
			// ---- 运输机自动投放（超阈值时额外加运输机）----
			int  PerInfantry = DefaultPerInfantry;  // 每多少个步兵加 1 架运输机（默认 8）
			int  PerTank = DefaultPerTank;          // 每多少个坦克加 1 架运输机（默认 4）
			char TransportName[64] = { 0 };         // 运输机类型 ID（默认 PDPLANE）
			AircraftTypeClass* Transport = nullptr; // 解析后的运输机类型（惰性解析）
			bool TransportWarned = false;           // "运输机找不到"只记一次日志
			// ---- 单位越多占领越快 ----
			bool MoreIsGood = false;                // 是否"单位越多越快"
			int  MoreIsGoodPercent = DefaultMoreIsGoodPercent; // 每多 1 个单位提速百分比
		};

			std::vector<TypeCfg> s_types;

			/// <summary>
			/// 已解析的自定义色盘缓存（进程内复用）。
			/// ★ 故意**不随场景清空** —— ConvertClass::CreateFromFile 会分配
			///   ConvertClass（含 blitter 表）与 BytePalette，重复载入会持续占用内存，
			///   故按文件名缓存，整个进程只载入一次。
			/// </summary>
			struct PalCache
			{
				char Name[64];
				ConvertClass* Pal;
			};

			std::vector<PalCache> s_pals;

			/// <summary>
			/// 按名载入 .pal（引擎接口，Phobos 亦在用：
			/// `ConvertClass::CreateFromFile(name, BytePalette*&, ConvertClass*&)`）。
			/// 失败时回退内置 palette 色盘（FileSystem::PALETTE_PAL）。
			/// </summary>
			ConvertClass* ResolvePalette(const char* pName)
			{
				if (!pName || !pName[0])
					return FileSystem::PALETTE_PAL;

				for (const PalCache& c : s_pals)
				{
					if (_stricmp(c.Name, pName) == 0)
						return c.Pal;
				}

				ConvertClass* pConvert = nullptr;
				BytePalette*  pRawPal  = nullptr;
				ConvertClass::CreateFromFile(pName, pRawPal, pConvert);

				if (!pConvert)
				{
					FS_LOG("[FallingStars] BattleFlag: 色盘 \"%s\" 载入失败 → 回退 palette\n", pName);
					pConvert = FileSystem::PALETTE_PAL;
				}
				else
				{
					FS_LOG("[FallingStars] BattleFlag: 色盘 \"%s\" 载入成功\n", pName);
				}

				PalCache c;
				strncpy_s(c.Name, sizeof(c.Name), pName, _TRUNCATE);
				c.Pal = pConvert;
				s_pals.push_back(c);
				return pConvert;
			}

			// -------------------------------------------------------------------
			// 进度条"视觉模式"（这些都只是【显示】，与占领计时无关）
			// -------------------------------------------------------------------
			enum BarMode
			{
				BarM_Follow = 0,   // 位置跟随占领计时（普通占领）
				BarM_Settle = 1,   // 正在"退回灰色点"
				BarM_Inherit = 2,  // 换人后：从灰点按计时比例涨到满
				BarM_Restore = 3,  // 归属方回归：从灰点涨回所属方颜色（进度恒 0，纯显示）
			};
			enum BarAfter
			{
				BarA_None = 0,     // 退到位后结束（进度条回到"已属某方"显示）
				BarA_Inherit = 1,  // 退到位后由"新占领方"从灰点涨上来
				BarA_Restore = 2,  // 退到位后"涨回当前所属方颜色"
			};

			// -------------------------------------------------------------------
			// 单位运行期状态（按 FootClass* + UniqueID 双键）
			// -------------------------------------------------------------------

			struct State
			{
				TechnoClass* Unit = nullptr;  // ★ 战旗载体：单位或建筑（两者都派生自 TechnoClass）
				DWORD        UnitId = 0;
				HouseClass*  Target = nullptr; // 正在被谁占领（进度条的归属）
				HouseClass*  FadeHouse = nullptr; // ★ 本次占领开始时"进度条上显示的颜色"来自哪个所属方
				                                  //   （首次占领 = 建筑当前所属方；【换人】= 换人前的占领方）
				int          Progress = 0;     // 已累计帧数（等价帧；用于进度条比例）
				float        ProgressAcc = 0.0f; // 浮点累加器 —— ★【占领计时】（换人时归零）
				// ★【进度条视觉】与【占领计时】是两个量：
				//   换人时"位置"继承（接着原占领方的条子走）、"计时"归零（新占领方从头计时）。
				int          BarMode = BarM_Follow;  // 进度条当前模式（见 BarMode）
				int          BarAfter = BarA_None;   // "退回灰点"退到位后进入的模式
				float        BarPos = 0.0f;          // 当前视觉位置（帧；Settle/Restore 用）
				HouseClass*  BarHouse = nullptr;     // 退回灰点过程中显示的颜色来源
				int          Range = 0;        // 该载体的统计半径（格）—— 范围指示圈用
				int          CircleMode = DefaultCircle;      // 指示圈显示时机
				int          CircleView = DefaultCircleView;  // 指示圈可见方
				bool         EnemyOnly = true;             // 只有敌对占领方才生效
				bool         AllyWarned = false;           // "盟友不触发"日志只打一次
				int          FillStyle = DefaultFillStyle; // 进度条填充方式
				int          FillInset = DefaultFillInset; // 纯色填充内缩像素
				int          FillIndex = DefaultFillIndex; // 要重着色的调色板索引
				int          FillNative = -1;              // 该索引的原生颜色（-1 = 取不到）
				bool         BarWhenOwned = true;          // 已有所属方时整条显示其颜色
				bool         FillWarned = false;           // "一个像素都没重着色"只报一次
				bool         AnyInRange = false;   // 本帧范围内是否有任一单位的
				bool         LocalInvolved = false;// 本地玩家方（含盟友）是否在范围内有单位
				bool         Seen = false;     // 本帧是否遍历到（用于清理失效项）
			};

			std::vector<State> s_states;

			/// <summary>范围内各所属方的计数缓冲（静态复用，避免每帧分配）。</summary>
			struct HouseCount
			{
				HouseClass* House;
				int Count;
			};

			std::vector<HouseCount> s_counts;

		/// <summary>
		/// 待空投的增援（占领成功时入队，OnFrame 末尾统一处理）。
		/// ★ 必须延后生成：OnFrame 正在遍历 FootClass::Array，就地 CreateObject
		///   会往该数组追加元素 → 遍历过程中数组可能重排/扩容，风险极高。
		///   入队后等本帧两个载体循环都跑完再生成，遍历已结束，安全。
		/// </summary>
		struct PendingReinforce
		{
			TechnoClass*     Carrier;  // 战旗载体（提供空投位置；已确保仍存活，见处理处复核）
			HouseClass*      House;    // 增援归属方（占领方）
			TechnoTypeClass* Type;     // 战旗类型（用于取回 TypeCfg 里的增援单位）
		};

		std::vector<PendingReinforce> s_pendingReinforce;

		/// <summary>
		/// 正在飞入、待其抵达目标上空再投放的【运输机投放任务】。
		/// ★ 只存飞机的 UniqueID（不存指针）：飞机飞出边界后会被删除，
		///   直接解引用旧指针 = 悬空指针崩溃；每帧用 ID 在 AircraftClass::Array
		///   里重新找回，找不到即视为已消失。
		/// </summary>
		struct PendingDrop
		{
			DWORD          PlaneId = 0;      // 运输机 UniqueID
			HouseClass*    House = nullptr;  // 投放单位的归属方
			CellStruct     Target {};        // 投放点（战旗所在格）
			UnitTypeClass* UnitType = nullptr; // 要投放的单位类型
			int            Remaining = 0;    // 该机还要投放几个
			int            Elapsed = 0;      // 已等待帧数（兜底：超时也投，防飞机异常卡住）
			int            DropTimer = 0;    // 距离下一次投放的帧数（一个接一个地投）
			bool           Started = false;  // 是否已进入投放区（开始后即使飞离也把本批投完）
			int            PerCellLimit = 1; // 每格最多放几个（载具 1 / 步兵 3）
		};

		std::vector<PendingDrop> s_pendingDrop;

		/// <summary>该次投放的兜底超时（帧）：超过就立刻在目标点投下，不等飞机到位。</summary>
		static constexpr int DropTimeoutFrames = 400;
		/// <summary>相邻两次投放的间隔帧数（越小投得越密；3 帧 ≈ 0.05 秒/个）。</summary>
		static constexpr int DropIntervalFrames = 3;
		/// <summary>进入投放区的水平判定半径（格）：飞机飞到目标这么近就开始逐个投放。</summary>
		static constexpr int DropZoneCells = 3;
		/// <summary>每格最多放几个：载具 1 个 / 步兵 3 个（避免空投单位重叠堆叠）。</summary>
		static constexpr int MaxPerCellVehicle = 1;
		static constexpr int MaxPerCellInfantry = 3;

		/// <summary>按 UniqueID 在 AircraftClass::Array 里找回飞机（找不到=已消失）。</summary>
		AircraftClass* FindAircraftById(DWORD id)
		{
			for (int i = 0; i < AircraftClass::Array.Count; ++i)
			{
				AircraftClass* p = AircraftClass::Array.Items[i];
				if (p && p->UniqueID == id)
					return p;
			}
			return nullptr;
		}

			/// <summary>
			/// 供【战术绘制阶段】使用的"范围指示圈"参数快照。
			///
			/// ★ 为什么存纯数据而不是存对象指针：
			///   范围的圆圈要在战术绘制阶段画（Game::DrawRadialIndicator 画到
			///   DSurface::Temp），而那个阶段与 OnFrame 的先后顺序不固定；更要紧的是
			///   `Game::DrawRadialIndicator` 内部会把世界坐标换算成屏幕坐标后**直接
			///   画线/画圆，对异常坐标没有任何保护** —— 一旦拿到失效载体或垃圾坐标，
			///   它会画出天文数字长度的线段 → **画面卡死**（且不产生崩溃快照）。
			///   所以：只在本帧 OnFrame 里（此时对象已通过 IsAlive/InLimbo/IsOnMap
			///   校验、坐标也校验过）把参数拍成纯数据，战术阶段只读这份快照。
			/// </summary>
			struct CircleDraw
			{
				CoordStruct Coords;   // 世界坐标（已贴地、已校验在有效格上）
				float       Radius;   // 半径（格）
				ColorStruct Color;    // 颜色
			};

			std::vector<CircleDraw> s_circles;

		/// <summary>单帧最多画多少个指示圈（防御性上限，避免异常时刷爆绘制）。</summary>
		static constexpr size_t MaxCirclesPerFrame = 32;

		// -------------------------------------------------------------------
		// 单位注册表查询（判定一个单位是"步兵"还是"载具/坦克"）
		//
		// ★ 为什么读注册表而不是看单位的 Category 字段：
		//   `Category`（Soldier / AFV / …）是**模组自定义**的字段，YR 原版没有、
		//   各个模组命名不统一（MO 里坦克是 AFV，原版是 Vehicle），不可靠。
		//   而 [InfantryTypes] / [VehicleTypes] 是 YR/Phobos/Ares 统一的
		//   **Enumerable 注册表**（Phobos Enumerable::LoadFromINIList 读的正是它），
		//   任何遵守注册表约定的单位/建筑/载具/步兵都在里面 → 判定最稳。
		//
		// 查法：把该注册表整段读进 s_regInfantry / s_regVehicle 两个字符串集合，
		//   之后按单位 ID（段名）查是否在集合内。
		//   注册表条目形如 `0=E1`（键=序号，值=单位 ID）。
		// -------------------------------------------------------------------
		std::vector<std::string> s_regInfantry;   // [InfantryTypes] 的所有单位 ID
		std::vector<std::string> s_regVehicle;    // [VehicleTypes]  的所有单位 ID
		bool s_regLoaded = false;

		/// <summary>把某个注册表段（如 "InfantryTypes"）的所有值读进 out（去重）。</summary>
		void LoadRegistry(CCINIClass* pINI, const char* section, std::vector<std::string>& out)
		{
			if (!pINI || !pINI->GetSection(section))
				return;
			const int n = pINI->GetKeyCount(section);
			for (int i = 0; i < n; ++i)
			{
				const char* key = pINI->GetKeyName(section, i);
				char id[64] = { 0 };
				if (pINI->ReadString(section, key, "", id, sizeof(id)) <= 0 || !id[0])
					continue;
				bool dup = false;
				for (const std::string& s : out)
					if (_stricmp(s.c_str(), id) == 0) { dup = true; break; }
				if (!dup)
					out.push_back(id);
			}
		}

		/// <summary>惰性加载注册表（每进程只读一次）。</summary>
		void EnsureRegistry()
		{
			if (s_regLoaded)
				return;
			s_regLoaded = true;
			// 单位类型注册表在 rules（YR 为 rulesmd.ini → INI_RA2MD；也兜底查 INI_Rules）
			if (CCINIClass::INI_Rules)
			{
				LoadRegistry(CCINIClass::INI_Rules, "InfantryTypes", s_regInfantry);
				LoadRegistry(CCINIClass::INI_Rules, "VehicleTypes",  s_regVehicle);
			}
			LoadRegistry(&CCINIClass::INI_RA2MD, "InfantryTypes", s_regInfantry);
			LoadRegistry(&CCINIClass::INI_RA2MD, "VehicleTypes",  s_regVehicle);
			FS_LOG("[FallingStars] BattleFlag: 注册表加载 步兵=%zu 载具=%zu\n",
				s_regInfantry.size(), s_regVehicle.size());
		}

		/// <summary>该单位 ID 是否注册为【步兵】。</summary>
		bool IsInfantryType(const char* id)
		{
			if (!id || !id[0]) return false;
			EnsureRegistry();
			for (const std::string& s : s_regInfantry)
				if (_stricmp(s.c_str(), id) == 0) return true;
			return false;
		}

		/// <summary>该单位 ID 是否注册为【载具/坦克】（在 VehicleTypes 且不在 InfantryTypes）。</summary>
		bool IsVehicleType(const char* id)
		{
			if (!id || !id[0]) return false;
			EnsureRegistry();
			for (const std::string& s : s_regVehicle)
				if (_stricmp(s.c_str(), id) == 0) return true;
			return false;
		}

		// -------------------------------------------------------------------
		// 小工具
		// -------------------------------------------------------------------

			// 前置声明：实现在文件后段（GetTypeCfg 里需要用到）
			int PalNativeColor(ConvertClass* pPal, int idx);

			inline int ClampInt(int v, int lo, int hi)
			{
				return FS::Draw::ClampInt(v, lo, hi);
			}

			// Rules → RA2MD 的两级查找已收进公共库 Core/INIHelpers.h。
			// 用 using 引入而不是包一层转发，调用点保持原样且不产生额外函数。
			using FS::INI::ReadIntAny;
			using FS::INI::ReadDoubleAny;
			using FS::INI::ReadStringAny;
			using FS::INI::ReadBoolAny;
			using FS::INI::ReadColorAny;

			/// <summary>
			/// 取单位类型的战旗配置（惰性读取 INI + 惰性加载 SHP）。
			/// ★ 启用条件：单位小节写了 BattleFlagStrength 且 ≥ 1。
			/// </summary>
			TypeCfg* GetTypeCfg(TechnoTypeClass* pType)
			{
				if (!pType)
					return nullptr;

				for (TypeCfg& c : s_types)
				{
					if (c.Type == pType)
						return c.Enabled ? &c : nullptr;
				}

				TypeCfg cfg;
				cfg.Type = pType;

				// 只有写了 BattleFlagStrength 才启用（避免其它单位被误武装）
				int strength = 0;
				const bool hasStrength = (pType->ID && pType->ID[0])
					&& ReadIntAny(pType->ID, Key_Strength, strength);

				if (!hasStrength || strength < 1)
				{
					s_types.push_back(cfg);      // 记录"该类型未启用"，下次直接短路
					return nullptr;
				}

				cfg.Enabled  = true;
				cfg.Strength = strength;

				int i = 0;
				if (ReadIntAny(pType->ID, Key_Range, i))
					cfg.Range = ClampInt(i, 1, MaxRange);
				if (ReadIntAny(pType->ID, Key_Time, i))
					cfg.Time = ClampInt(i, MinTime, MaxTime);
				if (ReadIntAny(pType->ID, Key_Offset, i))
					cfg.Offset = ClampInt(i, 0, MaxOffset);

				// 范围指示圈：显示时机（0-3）与可见方（0-2）
				if (ReadIntAny(pType->ID, Key_Circle, i))
					cfg.CircleMode = ClampInt(i, Circle_Off, Circle_Always);
				if (ReadIntAny(pType->ID, Key_CircleView, i))
					cfg.CircleView = ClampInt(i, View_All, View_LocalSide);

			bool b = true;
			if (ReadBoolAny(pType->ID, Key_EnemyOnly, b))
				cfg.EnemyOnly = b;

			b = true;
			if (ReadBoolAny(pType->ID, Key_BarWhenOwned, b))
				cfg.BarWhenOwned = b;

			// ★ 占领【非中立归属】建筑时，进度条按"旧色褪去 → 灰缓冲 → 新色漫上"绘制（默认开）
			b = true;
			if (ReadBoolAny(pType->ID, Key_CaptureFade, b))
				cfg.CaptureFade = b;

			if (ReadIntAny(pType->ID, Key_CaptureFadePercent, i))
				cfg.CaptureFadePercent = ClampInt(i, 5, 95);
			{
				double d = DefaultCaptureBufferTime;
				if (ReadDoubleAny(pType->ID, Key_CaptureBufferTime, d))
				{
					if (d < 0.0) d = 0.0;
					if (d > MaxCaptureBufferTime) d = MaxCaptureBufferTime;
					cfg.CaptureBufferTime = d;
				}
			}

			// ★ 占领方部队中途离开范围时：保留进度（停滞）还是归零（默认保留）
			b = true;
			if (ReadBoolAny(pType->ID, Key_KeepProgress, b))
				cfg.KeepProgress = b;

			// ★ 换人后"倒带回退"的速度（倍率，默认 2.0）
			{
				double d = DefaultRewindRate;
				if (ReadDoubleAny(pType->ID, Key_RewindRate, d))
				{
					if (d < 0.1) d = 0.1;
					if (d > MaxRewindRate) d = MaxRewindRate;
					cfg.RewindRate = d;
				}
			}

			// ---- 新增词条：友方占领许可 / 领先幅度 / 空投增援 ----
			b = false;
			if (ReadBoolAny(pType->ID, Key_AllensAttack, b))
				cfg.AllensAttack = b;

			if (ReadIntAny(pType->ID, Key_AmountLimited, i))
				cfg.AmountLimited = ClampInt(i, 0, MaxAmountLimited);

			b = false;
			if (ReadBoolAny(pType->ID, Key_Reinforcement, b))
				cfg.Reinforcement = b;

			// ★ BattleFlagReinforcementType 支持两种写法：
			//    ① "E1"       —— 只写单位名，数量取 BattleFlagReinforcementCount（默认 1）
			//    ② "12xE1"    —— "数字 x 单位名" 一体写法，数量直接由前缀给出
			//    解析规则：从左端吃掉连续数字（可含 'x'/'X' 分隔），剩余部分即单位 ID。
			ReadStringAny(pType->ID, Key_ReinforcementType, cfg.ReinforceTypeName, sizeof(cfg.ReinforceTypeName));
			{
				char* id = cfg.ReinforceTypeName;
				int n = 0;
				bool hasN = false;
				while (*id >= '0' && *id <= '9')
				{
					n = n * 10 + (*id - '0');
					hasN = true;
					++id;
					if (n > 100000) { n = 100000; }   // 防溢出
				}
				if (hasN)
				{
					// 跳过数字与单位名之间的 'x' / 'X'（以及可能的空格）
					while (*id == 'x' || *id == 'X' || *id == ' ') ++id;
					// 前缀数量优先（"12xE1" 里的 12 覆盖 ReinforcementCount）
					cfg.ReinforceCount = ClampInt(n, 1, MaxReinforceCount);
					// 把剩余单位名移回缓冲区开头
					char* dst = cfg.ReinforceTypeName;
					const char* src = id;
					while (*src) *dst++ = *src++;
					*dst = '\0';
				}
			}
			if (ReadIntAny(pType->ID, Key_ReinforcementCount, i))
				cfg.ReinforceCount = ClampInt(i, 1, MaxReinforceCount);

				// ---- 运输机载运投放（每架载 N 个）----
				if (ReadIntAny(pType->ID, Key_ReinforcePerInf, i))
					cfg.PerInfantry = ClampInt(i, 1, 1000);
				if (ReadIntAny(pType->ID, Key_ReinforcePerTank, i))
					cfg.PerTank = ClampInt(i, 1, 1000);
				// 运输机类型：★写了才固定使用；不写则【按占领方阵营自动选】
				//   （读其国家段的 ParaDrop.Aircraft —— 即 YR 各阵营专属空投机）。
				ReadStringAny(pType->ID, Key_ReinforceTransport, cfg.TransportName, sizeof(cfg.TransportName));

				// ---- 单位越多占领越快 ----
				b = false;
				if (ReadBoolAny(pType->ID, Key_MoreIsGood, b))
					cfg.MoreIsGood = b;
				if (ReadIntAny(pType->ID, Key_MoreIsGoodPercent, i))
					cfg.MoreIsGoodPercent = ClampInt(i, 0, MaxMoreIsGoodPercent);

				// 范围指示圈颜色：写了才固定；不写 = 跟随所属方颜色
				cfg.CircleFixed = ReadColorAny(pType->ID, Key_CircleColor, cfg.CircleColor);

				// 进度条填充方式 / 索引 / 内缩
				if (ReadIntAny(pType->ID, Key_FillStyle, i))
					cfg.FillStyle = ClampInt(i, Fill_None, Fill_Index);
				if (ReadIntAny(pType->ID, Key_FillIndex, i))
					cfg.FillIndex = ClampInt(i, 0, 255);
				if (ReadIntAny(pType->ID, Key_FillInset, i))
					cfg.FillInset = ClampInt(i, 0, MaxFillInset);

				if (ReadStringAny(pType->ID, Key_SHP, cfg.ShpName, sizeof(cfg.ShpName)) && cfg.ShpName[0])
				{
					// 未写扩展名时补 .shp
					if (!strchr(cfg.ShpName, '.'))
						strncat_s(cfg.ShpName, sizeof(cfg.ShpName), ".shp", _TRUNCATE);

					SHPStruct* pSHP = FileSystem::LoadSHPFile(cfg.ShpName);
					if (pSHP)
					{
						pSHP->Load();   // 解析文件头，保证 Width/Height/Frames 可用
						if (pSHP->Frames > 0)
							cfg.SHP = pSHP;
					}

					if (!cfg.SHP)
						FS_LOG("[FallingStars] BattleFlag: 进度条 SHP 载入失败 \"%s\"（该单位只占领、不画进度条）\n",
							cfg.ShpName);
				}

				// 底条色盘：BattleFlagPal（默认 palette）
				if (ReadStringAny(pType->ID, Key_Pal, cfg.PalName, sizeof(cfg.PalName)) && cfg.PalName[0])
				{
					if (!strchr(cfg.PalName, '.'))
						strncat_s(cfg.PalName, sizeof(cfg.PalName), ".pal", _TRUNCATE);
					cfg.Pal = ResolvePalette(cfg.PalName);
				}
				else
				{
					strncpy_s(cfg.PalName, sizeof(cfg.PalName), "palette.pal", _TRUNCATE);
					cfg.Pal = FileSystem::PALETTE_PAL;   // ★ 未指定 → 默认 palette 色盘
				}

				// ★ 要重着色的索引 → 该索引在色盘里的"原生颜色"
				//   （FillStyle=2 时用它逐像素对比、把 SHP 里该颜色的像素改成所属方颜色）
				cfg.FillNative = PalNativeColor(cfg.Pal, cfg.FillIndex);

				FS_LOG("[FallingStars] BattleFlag: 启用 [%s] 范围=%d格 阈值=%d 时间=%d帧 SHP=%s 色盘=%s 抬高=%dpx 指示圈=时机%d/可见%d 仅敌对=%s\n",
					pType->ID, cfg.Range, cfg.Strength, cfg.Time,
					cfg.SHP ? cfg.ShpName : "(无)", cfg.PalName, cfg.Offset,
					cfg.CircleMode, cfg.CircleView, cfg.EnemyOnly ? "yes" : "no");

				FS_LOG("[FallingStars] BattleFlag: [%s] 填充 方式=%d 索引=%d 原生色=0x%X(取到=%s) 内缩=%d 已属方整条显示=%s 指示圈颜色=%s\n",
					pType->ID, cfg.FillStyle, cfg.FillIndex, cfg.FillNative,
					(cfg.FillNative >= 0) ? "yes" : "no", cfg.FillInset,
					cfg.BarWhenOwned ? "yes" : "no",
					cfg.CircleFixed ? "固定" : "跟随所属方");

				FS_LOG("[FallingStars] BattleFlag: [%s] 新增 友方占领许可=%s 领先幅度=%d 增援=%s 增援单位=%s x%d\n",
					pType->ID, cfg.AllensAttack ? "yes" : "no", cfg.AmountLimited,
					cfg.Reinforcement ? "yes" : "no",
					cfg.ReinforceTypeName[0] ? cfg.ReinforceTypeName : "(无)", cfg.ReinforceCount);

				FS_LOG("[FallingStars] BattleFlag: [%s] 运输机 每步兵%d/每坦克%d架 类型=%s\n",
					pType->ID, cfg.PerInfantry, cfg.PerTank,
					cfg.TransportName[0] ? cfg.TransportName : "(无)");

				FS_LOG("[FallingStars] BattleFlag: [%s] 越多越快=%s 每多1单位+%d%%\n",
					pType->ID, cfg.MoreIsGood ? "yes" : "no", cfg.MoreIsGoodPercent);

				FS_LOG("[FallingStars] BattleFlag: [%s] 占领非中立建筑 旧色褪去=%s (褪完%d%% 缓冲%.2f秒)\n",
					pType->ID, cfg.CaptureFade ? "yes" : "no",
					cfg.CaptureFadePercent, cfg.CaptureBufferTime);

				FS_LOG("[FallingStars] BattleFlag: [%s] 占领方中途离开 保留进度=%s\n",
					pType->ID, cfg.KeepProgress ? "yes(停滞)" : "no(归零)");

				FS_LOG("[FallingStars] BattleFlag: [%s] 换人后倒带回退速度=%.2f 倍\n",
					pType->ID, cfg.RewindRate);

				s_types.push_back(cfg);
				return &s_types.back();
			}

			State* FindState(TechnoClass* pCarrier)
			{
				const DWORD id = pCarrier->UniqueID;
				for (State& st : s_states)
				{
					if (st.Unit == pCarrier && st.UnitId == id)
						return &st;
				}
				return nullptr;
			}

			HouseClass* GetOwner(TechnoClass* pCarrier)
			{
				// TechnoClass::Owner（YRpp 布局，Phobos 大量使用）—— 单位与建筑通用
				return pCarrier->Owner;
			}

			/// <summary>
			/// 取"用于显示的所属方颜色"（进度条填充色 / 范围指示圈颜色）。
			///   · 有有效所属方（含中立）→ 该所属方的 `HouseClass::Color`
			///     —— 中立所属方的颜色本来就是灰色，天然满足"中立默认灰"
			///   · 空指针 → 硬编码灰
			/// ★ 不依赖 `ColorScheme::Grey` 的枚举下标（那是原版专用、且已标记弃用，
			///   在 MO 这类改动过配色表的环境里不可靠）。
			/// </summary>
			ColorStruct GetHouseDisplayColor(HouseClass* pHouse)
			{
				if (pHouse)
					return pHouse->Color;

				ColorStruct fallback { 128, 128, 128 };   // 取不到所属方 → 灰
				return fallback;
			}

			/// <summary>
			/// 取色盘里某个索引的"原生颜色"（引擎表面的 16bit 颜色值）。
			/// ★ `ConvertClass::PaletteData` 就是按索引排布的原生色表
			///   （Phobos 取 PALETTE_PAL 的白色也是这么取的：
			///    `((uint16_t*)pConvert->PaletteData)[idx]`）。
			/// 返回 -1 表示取不到（调用方应跳过）。
			/// </summary>
			int PalNativeColor(ConvertClass* pPal, int idx)
			{
				if (!pPal || !pPal->PaletteData || idx < 0 || idx > 255)
					return -1;

				if (pPal->BytesPerPixel == 1)
					return reinterpret_cast<unsigned char*>(pPal->PaletteData)[idx];

				return reinterpret_cast<unsigned short*>(pPal->PaletteData)[idx];
			}

			/// <summary>ColorStruct → 引擎表面原生颜色（与色盘表同一格式）。</summary>
			int ColorToNative(const ColorStruct& c)
			{
				return Drawing::RGB_To_Int(c.R, c.G, c.B);
			}

			/// <summary>
			/// 该世界坐标是否【不受战争迷雾/黑幕遮挡】（本地玩家视角）。
			/// ★ 用于让范围指示圈"不穿过迷雾"。
			/// </summary>
			bool IsPointVisible(const CoordStruct& crd)
			{
				return !MapClass::Instance.IsLocationShrouded(crd)
					&& !MapClass::Instance.IsLocationFogged(crd);
			}

			/// <summary>
			/// 把 `DSurface::Composite` 上 [x0,x1) × [y0,y1) 区域内、颜色 == src 的
			/// 像素就地改写成 dst（进度条"按索引重着色"填充的实现）。
			/// 返回改写的像素数；-1 = 锁定失败 / 参数无效。
			/// ★ 与 Transitions 模块同一套 Lock/Unlock 用法（战术合成表面是 16bit）。
			/// </summary>
			int RecolorRegion(int x0, int x1, int y0, int y1,
				unsigned short src, unsigned short dst)
			{
				if (!DSurface::Composite || x1 <= x0 || y1 <= y0)
					return -1;
				if (src == dst)
					return 0;

				unsigned short* base = static_cast<unsigned short*>(
					DSurface::Composite->Lock(x0, y0));
				if (!base)
					return -1;   // 锁定失败 → 本帧跳过（安全）

				const int pitchW =
					DSurface::Composite->GetPitch() / static_cast<int>(sizeof(unsigned short));

				int changed = 0;
				for (int y = 0; y < (y1 - y0); ++y)
				{
					unsigned short* row = base + static_cast<size_t>(y) * pitchW;
					for (int x = 0; x < (x1 - x0); ++x)
					{
						if (row[x] == src)
						{
							row[x] = dst;
							++changed;
						}
					}
				}

				DSurface::Composite->Unlock();
				return changed;
			}

			/// <summary>
			/// 自绘"超武指示圈"外观：主环 + 略小一圈的暗色【内伴环】+ 缓慢自转的
			/// 外围【虚线环】+ 四方位外侧【短刻度】—— 不含从圆心出发的半径辐条。
			/// **逐采样点检查迷雾**，只画可见弧段 —— 圈不会穿过战争迷雾显示。
			/// 画到 `DSurface::Temp`（战术绘制阶段的表面）。
			/// </summary>
			void DrawFogAwareCircle(const CircleDraw& c)
			{
				DSurface* pSurf = DSurface::Temp;
				if (!pSurf)
					return;

				const int color = Drawing::RGB_To_Int(c.Color.R, c.Color.G, c.Color.B);
				const float radius = c.Radius * static_cast<float>(Unsorted::LeptonsPerCell);
				if (radius <= 0.0f)
					return;

				RectangleStruct clip = DSurface::ViewBounds;

				// 采样 → 屏幕坐标；返回 false 表示该点不可见/不在屏上（分段断开）
				auto toScreen = [&c, radius](float ang, float frac, Point2D& out) -> bool
				{
					CoordStruct p = c.Coords;
					p.X += static_cast<int>(cosf(ang) * radius * frac);
					p.Y += static_cast<int>(sinf(ang) * radius * frac);

					if (!IsPointVisible(p))
						return false;

					const auto client = TacticalClass::Instance->CoordsToClient(p);
					if (!client.second)
						return false;

					out = client.first;
					return true;
				};

				// 主色（所属方颜色）与暗色（伴环 / 虚线 / 刻度用，做出层次感）
				const int colMain = color;
				const int colDim = Drawing::RGB_To_Int(
					static_cast<int>(c.Color.R) * 55 / 100,
					static_cast<int>(c.Color.G) * 55 / 100,
					static_cast<int>(c.Color.B) * 55 / 100);

				// 通用画环：frac = 相对半径（1.0 = 指示圈本体）。
				//   dashOn/dashPeriod > 0 时按采样点做虚线；phase 用来让虚线缓慢自转。
				auto drawRing = [&](float frac, int col, int dashOn, int dashPeriod, int phase)
				{
					const int samples = 144;
					Point2D prev {};
					bool prevOk = false;
					for (int i = 0; i <= samples; ++i)
					{
						const float ang = 6.2831853f * static_cast<float>(i) / static_cast<float>(samples);
						Point2D cur {};
						const bool ok = toScreen(ang, frac, cur);

						bool draw = (ok && prevOk);
						if (draw && dashPeriod > 0)
						{
							const int m = ((i + phase) % dashPeriod + dashPeriod) % dashPeriod;
							draw = (m < dashOn);
						}
						if (draw)
							pSurf->DrawLineEx(&clip, &prev, &cur, col);

						prev = cur;
						prevOk = ok;
					}
				};

				// 虚线自转相位：每逻辑帧走 3 个采样点 → 约 48 帧转一圈的缓慢旋转
				const int spinPhase = static_cast<int>(Unsorted::CurrentFrame) * 3;

				// ---- ① 主环：指示圈本体（实际范围边界），实线满圈 ----
				drawRing(1.000f, colMain, 0, 0, 0);

				// ---- ② 内伴环：略小一圈的暗色实线 → 双线"描边"质感，更精致 ----
				drawRing(0.970f, colDim, 0, 0, 0);

				// ---- ③ 外围虚线环：暗色短虚线，缓慢自转（锁定 / 扫描感）----
				drawRing(1.080f, colDim, 3, 6, spinPhase);

				// ---- ④ 四方位外侧短刻度（上 / 右 / 下 / 左），只在环外，不含半径线 ----
				{
					for (int s = 0; s < 4; ++s)
					{
						const float ang = 1.5707963f * static_cast<float>(s);
						Point2D a {};
						Point2D b {};
						const bool okA = toScreen(ang, 1.000f, a);
						const bool okB = toScreen(ang, 1.055f, b);
						if (okA && okB)
							pSurf->DrawLineEx(&clip, &a, &b, colMain);
					}
				}
			}

			/// <summary>统计某格里现有的地面单位数（活着的、在场上的）。</summary>
			int CountUnitsInCell(CellStruct cell)
			{
				int n = 0;
				const int cnt = FootClass::Array.Count;
				for (int i = 0; i < cnt; ++i)
				{
					FootClass* p = FootClass::Array.Items[i];
					if (!p || !p->IsAlive || p->InLimbo || !p->IsOnMap)
						continue;
					if (CellClass::Coord2Cell(p->GetCoords()) == cell)
						++n;
				}
				return n;
			}

			/// <summary>
			/// 从 near 起由近及远找一个"未满"的落点格：
			///   格内单位数 &lt; perCellLimit（载具 1 / 步兵 3）且无建筑。
			///   找不到就返回 near（宁可和别的挤，也不投丢）。
			/// </summary>
			CellStruct FindFreeDropCell(CellStruct startCell, int perCellLimit)
			{
				if (perCellLimit < 1) perCellLimit = 1;
				for (int r = 0; r <= 5; ++r)
				{
					for (int dy = -r; dy <= r; ++dy)
					{
						for (int dx = -r; dx <= r; ++dx)
						{
							// 只看这一圈的边框（r=0 时就是中心一格）
							if (r > 0 && (dx != -r && dx != r) && (dy != -r && dy != r))
								continue;
							const CellStruct c {
								static_cast<short>(startCell.X + dx),
								static_cast<short>(startCell.Y + dy) };
							CellClass* pc = MapClass::Instance.TryGetCellAt(c);
							if (!pc || pc->GetBuilding())
								continue;
							if (CountUnitsInCell(c) < perCellLimit)
								return c;
						}
					}
				}
				return startCell;
			}

			/// <summary>
			/// 在【飞机当前位置附近】投放 1 个单位（挂伞下落），并保证落点【不超载】：
			///   载具一格最多 1 个、步兵一格最多 3 个（perCellLimit）。
			///   ★ 用于"一个接一个从运输机身上落下"的真实空投：把飞机当前坐标传进来，
			///     单位就从飞机附近开始下坠，拖成一串伞兵线；同时就近找空格避免重叠。
			/// </summary>
			bool DropOneUnitNear(HouseClass* pHouse, UnitTypeClass* pType, CoordStruct planePos, int perCellLimit)
			{
				if (!pHouse || !pType)
					return false;

				// 由飞机所在格起，就近找一个没超载的格子
				const CellStruct startCell = CellClass::Coord2Cell(planePos);
				const CellStruct cell = FindFreeDropCell(startCell, perCellLimit);
				CellClass* pCell = MapClass::Instance.TryGetCellAt(cell);
				if (!pCell)
					return false;

				CoordStruct loc = pCell->GetCoordsWithBridge();
				const int floor = MapClass::Instance.GetCellFloorHeight(loc);
				// 高度：跟随飞机高度（从飞机上落下）；太低则抬到空中兜底
				if (planePos.Z > floor + Unsorted::CellHeight)
					loc.Z = planePos.Z;
				else
					loc.Z = floor + ReinforceDropHeight;

				ObjectClass* pObj = pType->CreateObject(pHouse);
				if (!pObj)
					return false;
				FootClass* pUnit = static_cast<FootClass*>(pObj);
				if (pUnit->SpawnParachuted(loc))
					return true;
				pUnit->UnInit();
				return false;
			}

			/// <summary>
			/// 在指定格周围【伞降】一批单位（引擎原生空投 ObjectClass::SpawnParachuted，
			///   任意兵种可用，含载具/坦克）。逐个找"未满"的格子投放（载具 1/格、步兵 3/格），
			///   避免多个单位重叠堆在同一点。
			/// 参照 Phobos TechnoTypeExt::CreateUnit 流程：CreateObject → (被占则找空地) →
			///   高空坐标 → SpawnParachuted。
			/// </summary>
			int DropUnitsAt(HouseClass* pHouse, UnitTypeClass* pType, CellStruct center, int count, int perCellLimit)
			{
				if (!pHouse || !pType || count <= 0)
					return 0;

				int dropped = 0;
				CellStruct cursor = center;
				for (int k = 0; k < count; ++k)
				{
					// 从 cursor 起就近找一个没超载的格（载具 1 / 步兵 3）
					const CellStruct cell = FindFreeDropCell(cursor, perCellLimit);
					CellClass* pCell = MapClass::Instance.TryGetCellAt(cell);
					if (!pCell)
						continue;

					CoordStruct loc = pCell->GetCoordsWithBridge();
					loc.Z = MapClass::Instance.GetCellFloorHeight(loc) + ReinforceDropHeight;

					ObjectClass* pObj = pType->CreateObject(pHouse);
					if (!pObj)
						continue;
					FootClass* pUnit = static_cast<FootClass*>(pObj);
					if (pUnit->SpawnParachuted(loc))
					{
						++dropped;
						cursor = cell;   // 下一个从这格继续往外找
					}
					else
						pUnit->UnInit();
				}
				return dropped;
			}

			/// <summary>
			/// 占领成功后：派遣【运输机从地图边界飞入】，飞抵战旗上空时再由飞机
			///   把增援单位【投放】下来（单位挂伞落地）。
			///   运输机数量 = ceil(增援数量 / 每架载运量)，步兵按 PerInfantry、坦克按 PerTank。
			///   没有可用运输机时退化为"直接在战旗处伞降"（保证兵一定到场）。
			/// </summary>
			/// <param name="pCarrier">战旗载体（提供空投位置）。</param>
			/// <param name="pHouse">增援归属方（= 占领成功后的新所属方）。</param>
			/// <param name="cfg">载体类型配置（增援单位类型 / 数量 / 运输机 / 装载量）。</param>
			void SpawnReinforcementAirdrop(TechnoClass* pCarrier, HouseClass* pHouse, TypeCfg& cfg)
			{
				if (!pCarrier || !pHouse || !cfg.Reinforcement)
					return;

				// 惰性解析增援单位类型（只解析一次；找不到只记一次日志）
				if (!cfg.ReinforceUnit)
				{
					if (!cfg.ReinforceTypeName[0])
						return;   // 没写类型 → 静默跳过
					cfg.ReinforceUnit = UnitTypeClass::Find(cfg.ReinforceTypeName);
					if (!cfg.ReinforceUnit && !cfg.ReinforceWarned)
					{
						cfg.ReinforceWarned = true;
						FS_LOG("[FallingStars] BattleFlag: 增援单位 \"%s\" 找不到（跳过增援，占领不受影响）\n",
							cfg.ReinforceTypeName);
					}
				}
				if (!cfg.ReinforceUnit)
					return;

				const int count = (cfg.ReinforceCount > 0) ? cfg.ReinforceCount : 1;
				const CellStruct targetCell = CellClass::Coord2Cell(pCarrier->GetCoords());

				// ---- 投放点：建筑【旁边】的一个空地（不让飞机压到建筑本体上）----
				CellStruct dropCell = targetCell;
				{
					static const int kAdjX[4] = { 1, 0, -1, 0 };
					static const int kAdjY[4] = { 0, 1, 0, -1 };
					for (int i = 0; i < 4; ++i)
					{
						const CellStruct c {
							static_cast<short>(targetCell.X + kAdjX[i]),
							static_cast<short>(targetCell.Y + kAdjY[i]) };
						CellClass* pc = MapClass::Instance.TryGetCellAt(c);
						if (pc && !pc->GetBuilding() && !pc->GetContent())
						{
							dropCell = c;
							break;
						}
					}
				}

				// ---- 兵种判定（读注册表）→ 每架运输机载运量 ----
				// 步兵每 PerInfantry 个 1 架；坦克/载具每 PerTank 个 1 架。
			const bool isInf = IsInfantryType(cfg.ReinforceTypeName);
			const bool isVeh = !isInf && IsVehicleType(cfg.ReinforceTypeName);
			int perPlane = 0;   // 0 = 未注册兵种 → 1 架投全部
			if (isInf)      perPlane = cfg.PerInfantry;
			else if (isVeh) perPlane = cfg.PerTank;
			// 每格容量：步兵 3 / 其余（载具、未注册）1 —— 避免空投单位重叠
			const int perCellLimit = isInf ? MaxPerCellInfantry : MaxPerCellVehicle;

				// ---- 解析运输机类型 ----
				// 优先级：① BattleFlagReinforceTransport 指定机型（固定使用）
				//         ② 未指定 → 按【占领方阵营】自动选：读其国家段的 ParaDrop.Aircraft
				//            （YR/MO 各阵营专属空投机：UnitedStates→PDPLANEUS、USSR→PDPLANE2 …）
				//         ③ 再不行 → 兜底机型链
				AircraftTypeClass* pTransport = nullptr;

				if (cfg.TransportName[0])
				{
					if (!cfg.Transport)
						cfg.Transport = AircraftTypeClass::Find(cfg.TransportName);
					pTransport = cfg.Transport;
				}
				else
				{
					const char* countryId = (pHouse->Type && pHouse->Type->ID) ? pHouse->Type->ID : nullptr;
					char sidePlane[64] = { 0 };
					if (countryId
						&& ReadStringAny(countryId, "ParaDrop.Aircraft", sidePlane, sizeof(sidePlane))
						&& sidePlane[0])
					{
						pTransport = AircraftTypeClass::Find(sidePlane);
						if (pTransport)
							FS_LOG("[FallingStars] BattleFlag: 按阵营(%s)选运输机 → %s\n",
								countryId, sidePlane);
					}
				}

				if (!pTransport)
				{
					static const char* kFallbacks[] = {
						"PDPLANE", "PDPLANEUS", "PDPLANE2", "PDPLANE3",
						"PDPLANE4", "PDPLANE5", "CARGOPLANE", "TU16", "SPYP"
					};
					for (const char* nm : kFallbacks)
					{
						pTransport = AircraftTypeClass::Find(nm);
						if (pTransport)
						{
							FS_LOG("[FallingStars] BattleFlag: 运输机兜底 → %s\n", nm);
							break;
						}
					}
				}

				// 完全没有运输机 → 直接在建筑旁伞降全部（保证兵一定到场）
				if (!pTransport)
				{
					const int dropped = DropUnitsAt(pHouse, cfg.ReinforceUnit, dropCell, count, perCellLimit);
					if (dropped > 0)
						FS_LOG("[FallingStars] BattleFlag: 直接空投 %d 个 %s\n",
							dropped, cfg.ReinforceTypeName);
					return;
				}

				if (perPlane <= 0)
					perPlane = count;   // 未注册兵种：1 架投全部

				// ---- 分批：每架运输机负责一批，从边界飞入 → 抵达建筑旁边 → 投下 ----
				int remaining = count;
				int planes = 0;
				int guard = 0;
				while (remaining > 0 && guard < 64)
				{
					++guard;
					const int batch = (remaining < perPlane) ? remaining : perPlane;

					// 随机选一条地图边界（北/东/南/西），取边界格作为入场点
					const Edge edge = static_cast<Edge>(
						ScenarioClass::Instance->Random.RandomRanged(
							static_cast<int>(Edge::North), static_cast<int>(Edge::West)));
					const CellStruct edgeCell = MapClass::Instance.PickCellOnEdge(
						edge, dropCell, CellStruct::Empty,
						SpeedType::Winged, true, MovementZone::Normal);
					if (edgeCell == CellStruct::Empty)
					{
						// 取不到边界 → 直接投这批
						DropUnitsAt(pHouse, cfg.ReinforceUnit, dropCell, batch, perCellLimit);
						remaining -= batch;
						continue;
					}

					AircraftClass* pPlane = static_cast<AircraftClass*>(
						pTransport->CreateObject(pHouse));
					if (!pPlane)
					{
						DropUnitsAt(pHouse, cfg.ReinforceUnit, dropCell, batch, perCellLimit);
						remaining -= batch;
						continue;
					}

					// 在边界 Unlimbo（ScenarioInit 包裹，与 Phobos 一致）
					++Unsorted::ScenarioInit;
					const bool ok = pPlane->Unlimbo(CellClass::Cell2Coord(edgeCell), DirType::North);
					--Unsorted::ScenarioInit;
					if (!ok)
					{
						pPlane->UnInit();
						DropUnitsAt(pHouse, cfg.ReinforceUnit, dropCell, batch, perCellLimit);
						remaining -= batch;
						continue;
					}

					// 抬到该机型巡航高度；目标 = 建筑旁边（不是建筑本体）
					pPlane->SetHeight(static_cast<DWORD>(pTransport->GetFlightLevel()));
					CellClass* pDropCell = MapClass::Instance.TryGetCellAt(dropCell);
					if (pDropCell)
					{
						// ★ 关键修复：让飞机【朝目标并锁定目标】。
						//   之前只设了 Destination、且初始朝向为正北 → 侦察机 mission 无 Target
						//   时只会沿朝向直线飞走（表现为"随机出现、直线飞离、消失后才掉兵"）。
						//   这里把朝向、Target、Destination 三者都指向投放点。
						const DirStruct face = pPlane->GetTargetDirection(pDropCell);
						pPlane->PrimaryFacing.SetCurrent(face);
						pPlane->PrimaryFacing.SetDesired(face);
						pPlane->SetTarget(pDropCell);
						pPlane->SetDestination(pDropCell, true);
					}
					// 侦察机飞越任务：从边界飞入 → 越过投放点 → 继续飞出对侧边界消失
					pPlane->QueueMission(Mission::SpyplaneApproach, false);

					// 登记"待投放"：等飞机飞到投放点上空时再投这批
					PendingDrop pd;
					pd.PlaneId   = pPlane->UniqueID;
					pd.House     = pHouse;
					pd.Target    = dropCell;
					pd.UnitType  = cfg.ReinforceUnit;
					pd.Remaining = batch;
					pd.Elapsed   = 0;
					// 每格容量：载具 1 / 步兵 3（未注册兵种按载具=1 处理，保守不重叠）
					pd.PerCellLimit = isInf ? MaxPerCellInfantry : MaxPerCellVehicle;
					s_pendingDrop.push_back(pd);

					remaining -= batch;
					++planes;
				}

				if (planes > 0)
				{
					FS_LOG("[FallingStars] BattleFlag: 派遣 %d 架运输机飞入投放 %d 个 %s\n",
						planes, count, cfg.ReinforceTypeName);
				}
			}

			/// <summary>
			/// 进度条的"视觉位置"（帧）：按 BarMode 取 ——
			///   BarM_Settle / BarM_Restore → 显式位置 BarPos
			///   BarM_Inherit               → 从灰点(fadeFrames)起按占领计时比例涨到 Time
			///   BarM_Follow（普通）        → 占领计时器 ProgressAcc
			/// </summary>
			float BarPositionOf(const State& st, const TypeCfg* cfg)
			{
				const float total = static_cast<float>((cfg->Time > 0) ? cfg->Time : 1);
				const float fadeFrames = total
					* static_cast<float>(cfg->CaptureFadePercent) / 100.0f;

				switch (st.BarMode)
				{
				case BarM_Settle:
				case BarM_Restore:
					return st.BarPos;
				case BarM_Inherit:
					return fadeFrames + (st.ProgressAcc / total) * (total - fadeFrames);
				default:
					return st.ProgressAcc;   // BarM_Follow
				}
			}

			/// <summary>
			/// 处理一个"战旗载体"（单位或建筑，两者都派生自 TechnoClass）：
			/// 统计范围内所属方 → 判定归属 → 推进进度 → 变更所属方 → 绘制进度条。
			/// </summary>
			/// <param name="pCarrier">战旗载体（已在调用方做过存活/在场判定）。</param>
			/// <param name="footCount">FootClass::Array 的长度（本帧缓存的统计范围）。</param>
			void HandleCarrier(TechnoClass* pCarrier, int footCount)
			{
				TechnoTypeClass* pType = pCarrier->GetTechnoType();
				const TypeCfg* cfg = GetTypeCfg(pType);
				if (!cfg)
					return;

				// ---- 取得 / 建立本载体的运行期状态 ----
				State* st = FindState(pCarrier);
				if (!st)
				{
					State fresh;
					fresh.Unit   = pCarrier;
					fresh.UnitId = pCarrier->UniqueID;
					s_states.push_back(fresh);
					st = &s_states.back();
				}
				st->Seen = true;
				st->Range      = cfg->Range;        // 供战术绘制阶段的"范围指示圈"使用
				st->CircleMode = cfg->CircleMode;
				st->CircleView = cfg->CircleView;
				st->EnemyOnly  = cfg->EnemyOnly;
				st->FillStyle   = cfg->FillStyle;
				st->FillInset   = cfg->FillInset;
				st->FillIndex   = cfg->FillIndex;
				st->FillNative  = cfg->FillNative;
				st->BarWhenOwned = cfg->BarWhenOwned;

				// ---- 统计范围内各所属方的单位数（不含自身） ----
				// 口径：**只数 FootClass**（载具 / 步兵 / 飞行器），不含建筑 ——
				// 否则基地附近有建筑的所属方会永远占着战旗，别的方拿不走。
				const CellStruct here = CellClass::Coord2Cell(pCarrier->GetCoords());
				const int rangeSq = cfg->Range * cfg->Range;

				s_counts.clear();
				bool anyInRange = false;       // 范围内是否有任一单位
				bool localInvolved = false;    // 本地玩家方（含盟友）是否在范围内
				HouseClass* const pLocalHouse = HouseClass::CurrentPlayer;

				for (int j = 0; j < footCount; ++j)
				{
					FootClass* pOther = FootClass::Array.Items[j];
					if (!pOther || static_cast<TechnoClass*>(pOther) == pCarrier)
						continue;
					if (!pOther->IsAlive || pOther->InLimbo || !pOther->IsOnMap)
						continue;

					HouseClass* pOtherHouse = GetOwner(pOther);
					if (!pOtherHouse)
						continue;

					const CellStruct there = CellClass::Coord2Cell(pOther->GetCoords());
					const int dx = static_cast<int>(here.X) - static_cast<int>(there.X);
					const int dy = static_cast<int>(here.Y) - static_cast<int>(there.Y);
					if (dx * dx + dy * dy > rangeSq)
						continue;

					// 范围指示圈用：有单位在范围内 / 本地玩家方在范围内
					anyInRange = true;
					if (pLocalHouse
						&& (pOtherHouse == pLocalHouse || pOtherHouse->IsAlliedWith(pLocalHouse)))
						localInvolved = true;

					HouseCount* found = nullptr;
					for (HouseCount& hc : s_counts)
					{
						if (hc.House == pOtherHouse)
						{
							found = &hc;
							break;
						}
					}
					if (found)
						++found->Count;
					else
					{
						HouseCount hc { pOtherHouse, 1 };
						s_counts.push_back(hc);
					}
				}

				st->AnyInRange    = anyInRange;
				st->LocalInvolved = localInvolved;

			// ---- 找最大与并列个数（同时求"第二多"，供 BattleFlagAmountLimited 用）----
			int maxCount = 0;
			int winners = 0;
			int secondCount = 0;      // 第二多的所属方单位数
			HouseClass* winner = nullptr;
			for (const HouseCount& hc : s_counts)
			{
				if (hc.Count > maxCount)
				{
					secondCount = maxCount;   // 旧的最大 → 变成第二
					maxCount = hc.Count;
					winner = hc.House;
					winners = 1;
				}
				else if (hc.Count == maxCount)
				{
					++winners;
					if (secondCount < maxCount) secondCount = maxCount;
				}
				else if (hc.Count > secondCount)
				{
					secondCount = hc.Count;
				}
			}

			HouseClass* const currentOwner = GetOwner(pCarrier);

			// 己方（战旗当前所属方）在范围内的单位数 —— BattleFlagAllensAttack 用
			int ownerCount = 0;
			if (currentOwner)
			{
				for (const HouseCount& hc : s_counts)
				{
					if (hc.House == currentOwner) { ownerCount = hc.Count; break; }
				}
			}

			// ★ 敌我甄别（BattleFlagEnemyOnly，默认开）：
			//   只有"占领方与建筑【当前所属方】敌对"时才允许开始占领 ——
			//   建筑已属于盟友时不会被翻过来；中立建筑不属于任何人的盟友
			//   → 任何一方都能占（保持中立科技建筑可争夺）。
			//   ⚠️ 绝不能把空指针传进 IsAlliedWith；winner == currentOwner 由下面
			//      的"胜者已是所属方"分支单独处理，不参与这里的盟友判断。
			bool hostile = true;
			if (cfg->EnemyOnly && winner && currentOwner && winner != currentOwner)
				hostile = !currentOwner->IsAlliedWith(winner);

			// ★ BattleFlagAllensAttack（友方占领许可，默认 no）：
			//   开启后不论敌友 —— 只要"范围内最多单位方"比"己方单位数"多，就允许接管。
			//   （注意 winners==1 且 winner!=currentOwner 时，maxCount 必然 > ownerCount，
			//     这里仍显式判断以严格对应需求描述）
			bool canCapture;
			if (cfg->AllensAttack)
				canCapture = (winner && winner != currentOwner && maxCount > ownerCount);
			else
				canCapture = hostile;

			// ★ BattleFlagAmountLimited（领先幅度门限，默认 0 = 不额外要求）：
			//   存在两个及以上所属方且胜者唯一时，最多方需比第二名多出至少
			//   AmountLimited 个单位才允许占领；达不到 → 视作"归属未明"，进度停滞。
			//   对 AllensAttack 同样生效（此处统一判断，两者叠加）。
			bool marginOk = true;
			if (cfg->AmountLimited > 0 && winners == 1 && s_counts.size() >= 2)
				marginOk = ((maxCount - secondCount) >= cfg->AmountLimited);

			// ---- 归属判定 ----
			// ★ 进度保留规则（BattleFlagKeepProgress，默认 yes）：
			//   占领方部队【中途离开范围】/ 原所属方重新成为最多方时，进度【不清零】，
			//   停在原处（停滞），等占领方回来接着涨 —— 即"中途离开进度条也不会变"。
			//   只有"换人"（另一个所属方成为唯一胜者，走 ⑤）或占领完成才重新计时。
			const bool stallNow = (cfg->KeepProgress && st->Target != nullptr);

			if (!winner || maxCount < cfg->Strength)
			{
				// ① 不满足阈值（含占领方部队已离开 → 范围内无单位/不足）
				//    · 曾有占领方 → 【停滞】：进度与占领方都不动
				//    · 从没被占过 → 归零
				st->AllyWarned = false;
				// ★ 进度条正在播"退回灰点 / 涨回颜色"的收尾动画时【不清空】
				//   —— 该动画是纯显示（占领进度已为 0），不能被"单位数暂时不足"打断，
				//      否则条子会瞬间变成所属方满条（表现为"直接出现"）。
				if (!stallNow && st->BarMode == BarM_Follow)
				{
					st->Target = nullptr;
					st->FadeHouse = nullptr;
					st->BarMode = BarM_Follow;
					st->BarAfter = BarA_None;
					st->BarPos = 0.0f;
					st->BarHouse = nullptr;
					st->Progress = 0;
					st->ProgressAcc = 0.0f;
				}
			}
			else if (winners >= 2)
			{
				// ② 两个及以上所属方并列最多 → 进度条【停滞】：保持进度与目标不动
				st->AllyWarned = false;
			}
			else if (!marginOk)
			{
				// ②b 领先幅度不足（最多方未比第二名多出 AmountLimited）→ 同样停滞
				st->AllyWarned = false;
			}
			else if (winner == currentOwner)
			{
				// ③ 胜者就是【当前所属方】（原主的部队回来了 / 没走光）→ 无需占领
				//   ★ 用户需求：若此前有人在占领，则把占领进度【清零】，并让进度条
				//     【先退回灰色、再涨回当前所属方的颜色】—— 这一段进度恒为 0，纯显示。
				st->AllyWarned = false;

				const bool alreadyRestoring = (st->BarMode == BarM_Restore)
					|| (st->BarMode == BarM_Settle && st->BarAfter == BarA_Restore);
				if (!alreadyRestoring)
				{
					const float prevPos = BarPositionOf(*st, cfg);
					const bool hadBar = (st->Target != nullptr)
						|| (st->BarMode != BarM_Follow) || (prevPos > 0.0f);

					if (hadBar && cfg->CaptureFade && cfg->BarWhenOwned)
					{
						const float total = static_cast<float>((cfg->Time > 0) ? cfg->Time : 1);
						const float fadeFrames = total
							* static_cast<float>(cfg->CaptureFadePercent) / 100.0f;
						// 当前条子上显示的颜色：已过灰点 → 占领方的颜色；否则 → 褪色段颜色
						st->BarHouse = (prevPos > fadeFrames)
							? st->Target
							: (st->FadeHouse ? st->FadeHouse : currentOwner);
						st->BarPos = prevPos;
						st->BarMode = BarM_Settle;     // 先退回灰色点
						st->BarAfter = BarA_Restore;   // 再涨回当前所属方颜色
						FS_LOG("[FallingStars] BattleFlag: [%s] 所属方回归(帧%d) → 进度清零；进度条(%.0f帧) 先退回灰色点再涨回所属方颜色\n",
							pType->ID, Unsorted::CurrentFrame, static_cast<double>(prevPos));
					}
					else
					{
						st->BarMode = BarM_Follow;
						st->BarAfter = BarA_None;
						st->BarPos = 0.0f;
						st->BarHouse = nullptr;
					}
				}

				st->Target = nullptr;
				st->FadeHouse = nullptr;
				st->Progress = 0;
				st->ProgressAcc = 0.0f;
			}
			else if (!canCapture)
			{
				// ④ 不满足接管条件（未开 AllensAttack 且占领方为盟友）→ 不触发占领
				if (!st->AllyWarned)
				{
					st->AllyWarned = true;
					FS_LOG("[FallingStars] BattleFlag: [%s] 占领方与所属方为盟友 → 不触发占领\n",
						pType->ID);
				}
				// ★ 进度条正在播"退回灰点 / 涨回颜色"的收尾动画时【不清空】
				//   —— 该动画是纯显示（占领进度已为 0），不能被"单位数暂时不足"打断，
				//      否则条子会瞬间变成所属方满条（表现为"直接出现"）。
				if (!stallNow && st->BarMode == BarM_Follow)
				{
					st->Target = nullptr;
					st->FadeHouse = nullptr;
					st->BarMode = BarM_Follow;
					st->BarAfter = BarA_None;
					st->BarPos = 0.0f;
					st->BarHouse = nullptr;
					st->Progress = 0;
					st->ProgressAcc = 0.0f;
				}
			}
			else
			{
				// ⑤ 唯一胜者、满足阈值、领先达标、且允许接管 → 推进进度
				st->AllyWarned = false;
				if (st->Target != winner)
				{
					// ★ 换人（原本已有占领方）：【只继承"进度条位置"，不继承"占领进度"】——
					//   · 占领计时器归零（新占领方从头计时）；
					//   · 进度条位置沿用原占领方当前的视觉位置，先"退回灰色点"，
					//     灰色点（= CaptureFadePercent 处，约 45%）正是条子该起涨的地方，
					//     随后新占领方的颜色从那里一路涨到满。
					//   · 退回过程显示的颜色 = 换人前那个占领方（不是建筑当前所属方）。
					const bool switching = (st->Target != nullptr);
					// ★ 进度条正在播"退回灰点 / 涨回颜色"的收尾动画时，新占领方也【沿用】
					//   这条动画的当前位置（先继续退到灰点、再由新占领方涨上来），
					//   避免条子突然跳变成满条。
					const bool barBusy = (st->BarMode != BarM_Follow);
					if (cfg->CaptureFade && cfg->BarWhenOwned && (switching || barBusy))
					{
						// 换人前进度条的视觉位置（用换人前的状态算，必须在改 Target 之前）
						const float prevPos = BarPositionOf(*st, cfg);
						if (switching)
							st->BarHouse = st->Target;     // 换人：回缩显示的是原占领方
						else if (!st->BarHouse)
							st->BarHouse = st->FadeHouse ? st->FadeHouse : currentOwner;
						st->BarPos = prevPos;
						st->BarMode = BarM_Settle;     // 先退回灰色点
						st->BarAfter = BarA_Inherit;   // 再由新占领方从灰点涨上来
						FS_LOG("[FallingStars] BattleFlag: [%s] %s → 进度条沿用当前位置（%.0f 帧），先退回灰色点\n",
							pType->ID, switching ? "换人" : "新占领方接手",
							static_cast<double>(prevPos));
					}
					else
					{
						st->BarMode = BarM_Follow;
						st->BarAfter = BarA_None;
						st->BarPos = 0.0f;
						st->BarHouse = nullptr;
					}

					st->FadeHouse = (st->Target != nullptr) ? st->Target : currentOwner;
					st->Target = winner;
					st->Progress = 0;          // 占领计时归零：新占领方从头计时
					st->ProgressAcc = 0.0f;
					FS_LOG("[FallingStars] BattleFlag: [%s] %s（范围内 %d 个单位）\n",
						pType->ID, switching ? "换人接管" : "开始被占领", maxCount);
				}

				// ★ "退回灰色点"阶段：占领计时【冻结】（新占领方还没开始计时）；
				//   进度条的退回推进在下面统一处理（纯显示，与占领计时无关）。
				if (st->BarMode != BarM_Settle)
				{
					// ★ 每帧推进量：基础 1；BattleFlagMoreIsGood 开启时，范围内超出阈值的
					//   每多 1 个单位，速度 +MoreIsGoodPercent%（越多人占得越快）。
					float step = 1.0f;
					if (cfg->MoreIsGood)
					{
						const int extra = maxCount - cfg->Strength;   // 超出阈值的单位数
						if (extra > 0)
							step += static_cast<float>(extra) * (cfg->MoreIsGoodPercent / 100.0f);
					}
					st->ProgressAcc += step;
					st->Progress = static_cast<int>(st->ProgressAcc);

					if (st->Progress >= cfg->Time)
					{
						pCarrier->SetOwningHouse(winner, true);
						FS_LOG("[FallingStars] BattleFlag: [%s] 占领完成 → 变更所属方\n", pType->ID);
						// ★ 占领成功后空投增援（归属 = 新所属方 winner）。
						//   入队而非就地生成：OnFrame 正在遍历 FootClass::Array，
						//   就地 CreateObject 会往该数组追加元素 → 遍历中重排的风险。
						if (cfg->Reinforcement)
						{
							PendingReinforce pr;
							pr.Carrier = pCarrier;
							pr.House    = winner;
							pr.Type     = pType;
							s_pendingReinforce.push_back(pr);
						}
						st->Target = nullptr;
						st->FadeHouse = nullptr;   // 完成后进度条整体变成新所属方颜色
						st->BarMode = BarM_Follow;
						st->BarAfter = BarA_None;
						st->BarPos = 0.0f;
						st->BarHouse = nullptr;
						st->Progress = 0;
						st->ProgressAcc = 0.0f;
					}
				}
			}

			// ---- 进度条"退回灰点 / 涨回颜色"的推进（纯显示，与占领计时无关）----
			if (st->BarMode == BarM_Settle)
			{
				const float total = static_cast<float>((cfg->Time > 0) ? cfg->Time : 1);
				const float fadeFrames = total
					* static_cast<float>(cfg->CaptureFadePercent) / 100.0f;
				const float rate = static_cast<float>(cfg->RewindRate);

				if (st->BarPos > fadeFrames)
				{
					st->BarPos -= rate;
					if (st->BarPos < fadeFrames)
						st->BarPos = fadeFrames;
				}
				else if (st->BarPos < fadeFrames)
				{
					st->BarPos += rate;      // 还没到灰点 → 加速褪到灰
					if (st->BarPos > fadeFrames)
						st->BarPos = fadeFrames;
				}

				if (st->BarPos == fadeFrames)
				{
					if (st->BarAfter == BarA_Inherit && st->Target)
					{
						st->BarMode = BarM_Inherit;   // 新占领方从灰点按计时涨上来
						FS_LOG("[FallingStars] BattleFlag: [%s] 已退回灰色点（条子约 %d%%）→ 新占领方开始计时\n",
							pType->ID, cfg->CaptureFadePercent);
					}
					else if (st->BarAfter == BarA_Restore)
					{
						st->BarMode = BarM_Restore;   // 涨回当前所属方颜色（进度恒 0）
						FS_LOG("[FallingStars] BattleFlag: [%s] 已退回灰色点(帧%d) → 开始逐步涨回所属方颜色\n",
							pType->ID, Unsorted::CurrentFrame);
					}
					else
					{
						st->BarMode = BarM_Follow;
						st->BarAfter = BarA_None;
						st->BarHouse = nullptr;
					}
				}
			}
			else if (st->BarMode == BarM_Restore)
			{
				// ★ 从灰点【逐步涨回】"当前所属方颜色"（纯显示：占领进度始终为 0）。
				//   速度固定 1 帧/帧 —— 与正常占领时"新色从灰点漫上来"完全同速，
				//   所以看上去就是"所属方的颜色一点点涨满整条"，绝不是直接出现。
				//   （退回灰点用的是 BattleFlagRewindRate，涨回用自然速度。）
				const float total = static_cast<float>((cfg->Time > 0) ? cfg->Time : 1);
				st->BarPos += 1.0f;
				if (st->BarPos >= total)
				{
					// 涨满 = 条子整体回到所属方颜色（＝"已属某方"的显示），动画结束
					st->BarMode = BarM_Follow;
					st->BarAfter = BarA_None;
					st->BarPos = 0.0f;
					st->BarHouse = nullptr;
					FS_LOG("[FallingStars] BattleFlag: [%s] 所属方颜色已涨满(帧%d) → 动画结束（进度仍为 0）\n",
						pType->ID, Unsorted::CurrentFrame);
				}
			}

				// ---- 记录"范围指示圈"参数快照（真正的绘制在战术绘制阶段做）----
				// 在这里做是因为：此时 pCarrier 已通过 IsAlive/InLimbo/IsOnMap 校验、
				// st->Target / CurrentPlayer 等指针也都有效，可以安全判定"是否显示"，
				// 然后只把纯数据交给战术绘制阶段。
				const bool capturing = (st->Target != nullptr
					&& (st->Progress > 0
						|| st->BarMode == BarM_Settle
						|| st->BarMode == BarM_Inherit));
				// ★ "所属方回归"的收尾动画：进度条先退回灰点、再涨回所属方颜色（进度恒 0）
				const bool restoring = (st->BarMode == BarM_Restore)
					|| (st->BarMode == BarM_Settle && st->BarAfter == BarA_Restore);
				// 是否按"占领 / 动画"那套绘制（而不是"已属某方"的满条）
				const bool barAnim = (capturing || restoring);
				if (cfg->CircleMode != Circle_Off && s_circles.size() < MaxCirclesPerFrame)
				{
					bool show = false;
					switch (cfg->CircleMode)
					{
					case Circle_Always:    show = true;                              break;
					case Circle_InRange:   show = (st->AnyInRange || capturing);     break;
					case Circle_Capturing: show = capturing;                         break;
					default:               show = false;                             break;
					}

					// 可见方过滤（在这里判定完，快照里不留指针）
					if (show && cfg->CircleView == View_Capturer)
					{
						HouseClass* const pLocal = HouseClass::CurrentPlayer;
						show = (pLocal && st->Target
							&& (pLocal == st->Target || pLocal->IsAlliedWith(st->Target)));
					}
					else if (show && cfg->CircleView == View_LocalSide)
					{
						show = st->LocalInvolved;
					}

					if (show)
					{
						CoordStruct crd = pCarrier->GetCenterCoords();

						// ★★ 必须校验"坐标落在图上"：即使现在是自绘（不再走
						//     Game::DrawRadialIndicator 的裸坐标），也避免把垃圾
						//     坐标喂给坐标换算。
						const CellStruct cs = CellClass::Coord2Cell(crd);
						if (MapClass::Instance.TryGetCellAt(cs))
						{
							crd.Z = MapClass::Instance.GetCellFloorHeight(crd);

							CircleDraw cd;
							cd.Coords = crd;
							cd.Radius = static_cast<float>(cfg->Range);

							// ★ 颜色：默认跟随【所属方颜色】——
							//   正在占领 → 占领方颜色；否则 → 载体当前所属方颜色
							//   （中立 → 灰色）。写了 BattleFlagCircleColor 才固定。
							cd.Color = cfg->CircleFixed
								? cfg->CircleColor
								: GetHouseDisplayColor(capturing ? st->Target : currentOwner);

							s_circles.push_back(cd);
						}
					}
				}

				// ---- 绘制进度条 ----
				// 画的条件：正在被占领，或者（开关允许时）该载体已经属于某个
				// 非中立所属方 —— 后者对应"变成指定所属方后，填充色部分变成所属方颜色"。
				const bool barOwned = cfg->BarWhenOwned && currentOwner && !currentOwner->IsNeutral();
				if ((capturing || barOwned) && cfg->SHP && cfg->SHP->Frames > 0 && DSurface::Composite)
				{
					const int frames = cfg->SHP->Frames;
					const int time = (cfg->Time > 0) ? cfg->Time : 1;

					const auto client = TacticalClass::Instance->CoordsToClient(pCarrier->GetCoords());
					if (client.second)   // 载体在视野内才画
					{
						// ★ DrawSHP 的 pos 是【画布左上角】，帧矩形落在 pos + (帧Left, 帧Top)
						//   —— 实证：CC_Draw_Shape 在 0x4af03c 做居中时用的是
						//   `SHP->Width/2 - frame.Left`（用画布宽而非帧宽）。
						//   因此这里用【帧矩形】反推画布位置，进度条才能精确居中。
						const RectangleStruct fb = cfg->SHP->GetFrameBounds(frames - 1);
						int frameLeft = fb.X, frameTop = fb.Y;
						int frameW = fb.Width, frameH = fb.Height;
						if (frameW <= 0 || frameH <= 0)   // 拿不到帧矩形 → 退回画布尺寸
						{
							frameLeft = 0; frameTop = 0;
							frameW = cfg->SHP->Width;
							frameH = cfg->SHP->Height;
						}

						Point2D pos;
						pos.X = client.first.X - (frameLeft + frameW / 2);
						pos.Y = client.first.Y - cfg->Offset - (frameTop + frameH);

						const RectangleStruct& view = DSurface::ViewBounds;
						const int viewL = view.X;
						const int viewR = viewL + view.Width;

						// ① 底图：整条铺满（保留你画的边框 / 底纹 / 填充区底色），
						//    第 0 帧 + BattleFlagPal。
						RectangleStruct full = view;
						DSurface::Composite->DrawSHP(
							cfg->Pal, cfg->SHP, 0, &pos, &full,
							BlitterFlags::bf_400, 0, 0, ZGradient::Ground, 1000, 0,
							nullptr, 0, 0, 0);

						// ② 填充：宽度 + 颜色
						//   · 占领【非中立归属】的建筑 + 开启 BattleFlagCaptureColorFade（默认）：
						//     按【旧色褪去 → 灰色缓冲 → 新色漫上】绘制（底条本身是灰色，
						//     所以褪掉处不画即可露出灰底）——
						//       0% → CaptureFadePercent(=45)  ：旧所属色从【右端往左】褪去
						//       + CaptureBufferTime(=0.1秒)    ：【缓冲期】只剩灰底，不画填充
						//       → 100%                         ：新所属色从【左端往右】漫满整条
						//   · 其余情况沿用原行为：
						//     中立 / 无主建筑被占领 = 宽度按进度增长、颜色 = 占领方颜色
						//     已属某方（未在占领）   = 满格、颜色 = 当前所属方颜色
						//   ★ 归属方回归的收尾动画（restoring）也走这一套（进度恒 0，纯显示）
						const bool colorFade = cfg->CaptureFade && cfg->BarWhenOwned
							&& currentOwner && !currentOwner->IsNeutral()
							&& (restoring
								|| (capturing && st->Target && currentOwner != st->Target));

						// ★ 进度条的"视觉位置"（帧）——与"占领计时"分开：
						//   普通 = 计时器；换人后 = 位置继承；回归 = 退回灰点后涨回所属方颜色。
						const float barPosF = BarPositionOf(*st, cfg);

						int filledW = 0;
						if (barAnim)
						{
							filledW = static_cast<int>(
								static_cast<double>(frameW) * barPosF / static_cast<double>(time));
						}
						else if (barOwned)
						{
							filledW = frameW;
						}
						if (filledW > frameW) filledW = frameW;

						if (filledW > 0 || colorFade)
						{
							const int barX = pos.X + frameLeft;
							int x0 = barX;
							int x1 = barX + filledW;
							if (x0 < viewL) x0 = viewL;
							if (x1 > viewR) x1 = viewR;

							// 非分段时的单色：占领中 = 占领方色；否则（含"回归"动画）= 当前所属方色
							const ColorStruct colSingle = GetHouseDisplayColor(
								st->Target ? st->Target : currentOwner);

							// 用当前填充样式，把 [ax, bx) 这一横段涂成颜色 col。
							//   Fill_Index：把底图里"颜色 == FillIndex 原生色"（以及可选的
							//     extraSrcNative —— 前一段已经涂上去的中立色）的像素就地改写成 col；
							//   Fill_Solid：纯色矩形（帧矩形向内缩 FillInset，保住边框）。
							auto fillSeg = [&](int ax, int bx, const ColorStruct& col, int extraSrcNative)
							{
								int a = ax;
								int b2 = bx;
								if (a < viewL) a = viewL;
								if (b2 > viewR) b2 = viewR;
								if (b2 <= a)
									return;

								if (cfg->FillStyle == Fill_Index && cfg->FillNative >= 0)
								{
									const int y0 = pos.Y + frameTop;
									const int y1 = y0 + frameH;
									const short src = static_cast<short>(cfg->FillNative);
									const short dst = static_cast<short>(ColorToNative(col));

									const int changed = RecolorRegion(a, b2, y0, y1, src, dst);
									// 覆盖到"上一段已经涂成中立色"的像素时要一并改写，
									// 否则重着色只认占位色、灰会留在原地。
									if (extraSrcNative >= 0 && extraSrcNative != static_cast<int>(src))
										RecolorRegion(a, b2, y0, y1,
											static_cast<short>(extraSrcNative), dst);

									if (changed == 0 && !st->FillWarned)
									{
										st->FillWarned = true;
										FS_LOG("[FallingStars] BattleFlag: [%s] 填充重着色命中 0 像素 —— 请检查 BattleFlagFillIndex(=%d)/BattleFlagPal 是否与 SHP 匹配（索引原生色=0x%X 目的色=0x%X）\n",
											pType->ID, cfg->FillIndex,
											static_cast<unsigned>(static_cast<unsigned short>(src)),
											static_cast<unsigned>(static_cast<unsigned short>(dst)));
									}
								}
								else if (cfg->FillStyle == Fill_Solid)
								{
									const int inset = cfg->FillInset;
									int l = a + inset;
									int r = b2 - inset;
									const int t = pos.Y + frameTop + inset;
									const int b = pos.Y + frameTop + frameH - inset;

									if (l < viewL) l = viewL;
									if (r > viewR) r = viewR;

									if (r > l && b > t)
									{
										ColorStruct color = col;
										RectangleStruct fillRect;
										fillRect.X = l;
										fillRect.Y = t;
										fillRect.Width  = r - l;
										fillRect.Height = b - t;
										DSurface::Composite->FillRectTrans(&fillRect, &color, 100);
									}
								}
								// FillStyle == Fill_None → 只画底图
							};

							// ★★ 归属方回归的收尾：这里【显式】绘制，不走下面那套分段逻辑，
							//     保证它一定是"从灰点一点点涨满所属方颜色"，不会被任何条件跳过。
							if (st->BarMode == BarM_Restore)
							{
								const float totalF = static_cast<float>((time > 0) ? time : 1);
								float fadeF = totalF
									* static_cast<float>(cfg->CaptureFadePercent) / 100.0f;
								if (fadeF < 0.0f) fadeF = 0.0f;
								const float span = totalF - fadeF;   // 灰点 → 满 的跨度
								float t = (span > 0.0f) ? ((barPosF - fadeF) / span) : 1.0f;
								if (t < 0.0f) t = 0.0f;
								if (t > 1.0f) t = 1.0f;

								const int w = static_cast<int>(static_cast<double>(frameW) * t);
								if (w > 0)
									fillSeg(barX, barX + w, GetHouseDisplayColor(currentOwner), -1);
							}
							else if (colorFade)
							{
								// ★ 三段：旧色从右往左【褪去】→ 灰色【缓冲期】→ 新色从左往右【漫上】
								//   （底条本身就是灰色，所以"褪掉"的地方不画东西，自然露出灰底）
								//   ★ 全部按【帧】算（本项目 60 帧 = 1 秒），所以缓冲期可以直接写秒数。
								//   ★ 位置用【进度条视觉位置 barPosF】而不是占领计时 ——
								//     换人后位置是继承来的（先退回灰点、再从灰点起涨）。
								const float pf = barPosF;
								const float totalF = static_cast<float>((time > 0) ? time : 1);

								float fadeFrames = totalF
									* static_cast<float>(cfg->CaptureFadePercent) / 100.0f;
								if (fadeFrames < 1.0f) fadeFrames = 1.0f;

								float bufFrames = static_cast<float>(
									cfg->CaptureBufferTime * FramesPerSecond);
								if (bufFrames < 0.0f) bufFrames = 0.0f;

								float newStartF = fadeFrames + bufFrames;   // 新色开始的帧
								if (newStartF > totalF - 1.0f) newStartF = totalF - 1.0f;
								if (newStartF < fadeFrames) newStartF = fadeFrames;
								const float newFrames = totalF - newStartF;  // 新色漫满所需的帧

								// ★ 褪色段（"往回缩"的那一段）用的颜色 = 本次占领开始时
								//   进度条上原有的颜色来源：
								//     首次占领 → 建筑当前所属方颜色；
								//     【换人】 → 换人前那个占领方的颜色（不是挂载载体的所属方）。
								//   ★ 正在【退回灰色点】时，整条只用【占领方】的颜色（回缩的就是它）；
								//     退到位后涨上来的颜色：换人交接 → 新占领方；所属方回归 → 当前所属方。
								const bool settling = (st->BarMode == BarM_Settle);
								const ColorStruct colOld = settling
									? GetHouseDisplayColor(st->BarHouse ? st->BarHouse : currentOwner)
									: GetHouseDisplayColor(st->FadeHouse ? st->FadeHouse : currentOwner);
								const ColorStruct colNew = settling
									? colOld
									: GetHouseDisplayColor(st->Target ? st->Target : currentOwner);
								const int oldNative = ColorToNative(colOld);

								// 阶段 1：旧所属色 —— 从【右端】往左褪，剩余的左段继续显示旧色
								if (pf < fadeFrames && cfg->BarWhenOwned)
								{
									const float t1 = pf / fadeFrames;
									const int remaining = frameW
										- static_cast<int>(static_cast<float>(frameW) * t1);
									if (remaining > 0)
										fillSeg(barX, barX + remaining, colOld, -1);
								}

								// 阶段 2：缓冲期（fadeFrames → newStartF）—— 不画任何填充，整条只剩灰底，
								//   确保"旧色褪干净"之后新色才开始漫上来。

								// 阶段 3：新所属色 —— 从【左端】往右漫上，100% 时铺满整条
								if (pf > newStartF && newFrames > 0.0f)
								{
									float t3 = (pf - newStartF) / newFrames;
									if (t3 > 1.0f) t3 = 1.0f;
									const int w3 = static_cast<int>(static_cast<float>(frameW) * t3);
									if (w3 > 0)
										fillSeg(barX, barX + w3, colNew, oldNative);
								}
							}
							else
							{
								fillSeg(x0, x1, colSingle, -1);
							}
						}
					}
				}
			}

		} // anonymous namespace

		// -------------------------------------------------------------------
		// 对外接口
		// -------------------------------------------------------------------

		void ClearAll()
		{
			FS_LOG("[FallingStars] BattleFlag: 清空（场景切换）单位=%zu 类型缓存=%zu\n",
				s_states.size(), s_types.size());
			s_states.clear();
			s_types.clear();   // SHP 指针与 INI 都重新解析
			s_counts.clear();
			s_circles.clear();
			s_pendingReinforce.clear();   // 场景切换：丢弃未落地的空投（载体指针已失效）
			s_pendingDrop.clear();        // 场景切换：丢弃未完成的运输机投放任务（飞机已随场景清空）
		}

		void OnFrame()
		{
			// 指示圈快照：每帧重采（战术绘制阶段只读它）
			s_circles.clear();

			// 本帧未见到的状态标记好，末尾清理（避免解引用已失效的载体指针）
			for (State& st : s_states)
				st.Seen = false;

			// 统计范围的长度本帧缓存一次（两个遍历共用）
			const int footCount = FootClass::Array.Count;

			// ---- 载体 ①：单位（载具 / 步兵 / 飞行器）----
			for (int i = 0; i < footCount; ++i)
			{
				FootClass* pUnit = FootClass::Array.Items[i];
				if (!pUnit || !pUnit->IsAlive || pUnit->InLimbo || !pUnit->IsOnMap)
					continue;

				HandleCarrier(pUnit, footCount);
			}

			// ---- 载体 ②：建筑（如中立科技前哨站）----
			// BuildingClass 派生自 TechnoClass，Owner / SetOwningHouse / GetCoords 全部通用。
			const int bldCount = BuildingClass::Array.Count;
			for (int i = 0; i < bldCount; ++i)
			{
				BuildingClass* pBld = BuildingClass::Array.Items[i];
				if (!pBld || !pBld->IsAlive || pBld->InLimbo || !pBld->IsOnMap)
					continue;

				HandleCarrier(pBld, footCount);
			}

			// ---- 处理本帧占领成功后排入的【空投增援】----
			// 放在两个载体循环之后：此时已不再遍历 FootClass::Array，
			// CreateObject 往数组追加元素是安全的。
			if (!s_pendingReinforce.empty())
			{
				for (const PendingReinforce& pr : s_pendingReinforce)
				{
					// 复核：载体可能在本帧内已被销毁 → 跳过，绝不解引用失效指针
					if (!pr.Carrier || !pr.Carrier->IsAlive || pr.Carrier->InLimbo || !pr.Carrier->IsOnMap)
						continue;
					if (!pr.House || !pr.Type)
						continue;

					TypeCfg* cfg = GetTypeCfg(pr.Type);
					if (cfg)
						SpawnReinforcementAirdrop(pr.Carrier, pr.House, *cfg);
				}
				s_pendingReinforce.clear();
			}

			// ---- 处理运输机投放任务：飞机飞过投放区 → 每隔几帧从飞机身上投下 1 个 ----
			// 同样放在载体循环之后（投放的 CreateObject 会追加 FootClass::Array）。
			if (!s_pendingDrop.empty())
			{
				for (size_t k = 0; k < s_pendingDrop.size(); )
				{
					PendingDrop& pd = s_pendingDrop[k];
					AircraftClass* pPlane = FindAircraftById(pd.PlaneId);

					// 飞机已消失（飞出边界 / 被击落）→ 若还有没投的，在目标点补投，然后移除
					if (!pPlane)
					{
						if (pd.Remaining > 0 && pd.UnitType && pd.House)
						{
							const int d = DropUnitsAt(pd.House, pd.UnitType, pd.Target, pd.Remaining, pd.PerCellLimit);
							if (d > 0)
								FS_LOG("[FallingStars] BattleFlag: 运输机离场，补投 %d 个\n", d);
						}
						s_pendingDrop.erase(s_pendingDrop.begin() + k);
						continue;
					}

					++pd.Elapsed;

					const CoordStruct pc = pPlane->GetCoords();

					// 是否已进入投放区（水平距离 < DropZoneCells 格）或兜底超时
					bool inZone = (pd.Elapsed >= DropTimeoutFrames);
					if (!inZone)
					{
						const CoordStruct tc = CellClass::Cell2Coord(pd.Target);
						const int dx = pc.X - tc.X;
						const int dy = pc.Y - tc.Y;
						const int R  = DropZoneCells * Unsorted::LeptonsPerCell;
						if (dx * dx + dy * dy <= R * R)
							inZone = true;
					}
					// 一旦开始投放就保持（飞机速度快时可能一帧掠出判定圈，但本批要投完）
					if (inZone)
						pd.Started = true;

					// ★ 一个接一个：进入投放区后，每隔 DropIntervalFrames 帧，从
					//   【飞机当前坐标】投下 1 个单位 —— 单位挂伞从飞机高度落下，
					//   飞机边飞边投，自然拖成一条伞兵线（而非到点一次性刷一堆）。
					if (pd.Started && pd.Remaining > 0 && pd.UnitType && pd.House)
					{
						if (pd.DropTimer <= 0)
						{
							if (DropOneUnitNear(pd.House, pd.UnitType, pc, pd.PerCellLimit))
								--pd.Remaining;
							pd.DropTimer = DropIntervalFrames;
						}
						else
						{
							--pd.DropTimer;
						}
					}

					// 投完就移除该任务（飞机自行飞离消失）
					if (pd.Remaining <= 0)
					{
						s_pendingDrop.erase(s_pendingDrop.begin() + k);
						continue;
					}
					++k;
				}
			}

			// ---- 清理本帧没见到的状态（载体已死/离场） ----
			for (size_t k = 0; k < s_states.size(); )
			{
				if (!s_states[k].Seen)
					s_states.erase(s_states.begin() + k);
				else
					++k;
			}
		}

		void DrawRangeCircles()
		{
			// ★ 只读 OnFrame 里拍好的【纯数据】快照：不做任何引擎对象解引用。
			// ★ 自绘（圆环 + 8 辐条）并逐采样点检查战争迷雾/黑幕 ——
			//   被迷雾遮住的部分不画，因此圈不会"穿过迷雾"显示。
			for (const CircleDraw& c : s_circles)
				DrawFogAwareCircle(c);
		}

	} // namespace BattleFlag
} // namespace FS

// ===========================================================================
// 范围指示圈（超武指示圈）
//
// ★ 为什么必须单独挂一个 hook、而不能挂在共享渲染点 0x4F4583：
//   `Game::DrawRadialIndicator`（0x456980）内部用的是
//     `TacticalClass::Instance`(0x887324) 的坐标换算 + `DSurface::Temp`(0x887314)
//   —— 即它画在**战术绘制那一路的表面上**（反汇编：0x4569EC 读 0x887324、
//   0x456AC2/0x456B50/0x456BE4 读 0x887314）。而 0x4F4583 已经在"战术画面
//   合成进 Composite 之后"，在那里调用会画到 Temp 上而看不见。
//
//   因此挂 **0x6D468A**：它是引擎刚调用完"建筑指示圈绘制"(0x6DBE20，被 0x6D467F
//   调用一次) 之后的【下一条】指令（`mov eax,[0x886FA4]`，ViewBounds.Y），
//   仍处于同一段战术叠加绘制流程里 —— 和第 0x6DBFAE / 0x6DC379 / 0x6DC3EE 处的
//   超武指示圈绘制同源。Phobos 占的是 0x6D4656，Ares 占的是 0x6D4684（旧地址），
//   二者都与本地址(0x6D468A)不冲突 —— 这才是当初要避开的点。
//
// ⚠️ size = 5 → 覆盖 `mov eax,[0x886FA0+4]`（= DSurface::ViewBounds.Y）。注意：
//   前一条 `mov edx,[0x886FA0]`(ViewBounds.X) 现在【不在】本 hook 的覆盖范围内，
//   它照常执行，所以 EDX 仍由游戏正确设置；本 hook 只需把被覆盖的 EAX 写回即可。
//   若少写 EAX，后续 0x6D4694 拼 RectangleStruct 时会用上垃圾 Y，圈位偏移。
// ===========================================================================
DEFINE_HOOK(0x6D468A, BattleFlag_DrawRangeCircles, 0x5)
{
	// 只打一次：用于确认该战术绘制阶段的 hook 确实被执行（否则说明挂错了位置）
	static bool s_logged = false;
	if (!s_logged)
	{
		s_logged = true;
		FS_LOG("[FallingStars] BattleFlag: 范围指示圈 hook 已激活（0x6D468A，战术绘制阶段，避开 Phobos/Ares 的 0x6D4684）\n");
	}

	FS::BattleFlag::DrawRangeCircles();

	// 复现被跳板覆盖的 `mov eax, dword ptr [0x886FA4]`
	R->EAX(*reinterpret_cast<int*>(0x886FA4u));
	return 0;
}

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class BattleFlagModule final : public FS::IModule
{
public:
	static BattleFlagModule& Instance()
	{
		static BattleFlagModule instance;
		return instance;
	}

	const char* Name() const override { return "BattleFlag"; }

	void OnScenarioClear() override
	{
		FS::BattleFlag::ClearAll();
	}
};

REGISTER_MODULE(BattleFlagModule)
