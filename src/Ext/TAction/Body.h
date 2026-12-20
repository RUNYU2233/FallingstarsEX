#pragma once

#include <YRpp.h>
#include <map>
#include <string>
#include <vector>

namespace FS
{

	// ===========================================================================
	// 触发结果 527「记录状态」/ 528「回溯状态」— FallingStars 自定义触发动作
	//
	// 527：把一个"状态槽"绑定到一组单位快照上。状态槽由 FA2 在动作里【按名字
	//      注册】（P2 字符串），不需要任何中央登记表，也不占全局编号 —— 语义上
	//      就是地图作者自定义的一个局部变量：写多少名字就有多少槽（上限 64）。
	//      快照内容：单位类型、所属方、坐标、血量/最大血量、老兵等级、朝向、
	//      当前任务（静止类任务会在复原时重新套用）。
	//      筛选条件与动作 520 完全同构：所属方 + 单位种类 +（可选）科技类型。
	//
	// 528：按同样的筛选条件回溯某个状态槽，是【可撤销的开关】：
	//        第 1 次触发 → 先把当前地图上符合条件的单位拍一张"现场快照"存进槽里
	//                      （撤销用），再把这些单位清除，然后按记录快照重建；
	//        第 2 次触发 → 清除当前地图上符合条件的单位（即上一次复原出来的那批），
	//                      再把"现场快照"重建回来（撤销复原）；
	//        第 3 次触发 → 又回到第 1 次的行为（重新拍现场、复原）。
	//      槽不存在（没先记录过）时只记录一条日志，不动地图。
	//
	// 地图 [Actions] 段参数布局（P1 由 DLL 强制成 4 = 文本模式，无需手填）：
	//   527：P2=状态槽名(字符串), P3=筛选目标, P4=指定所属方,
	//        P5=单位种类, P6=科技类型(注册名，可留空)
	//   528：与 527 完全相同（同名槽才会命中；两个动作共用一套参数解析）
	//
	//   P3 目标（与 520 的 FA2 下拉同编号）：0=敌方 / 1=己方 / 2=同盟 /
	//      3=全部 / 4=指定所属方（此时 P4 生效）。越界/负值按 3=全部 处理；
	//      ★ 0 是合法的"敌方"，不能用它表示"没填" —— 要全图请显式选「全部」。
	//   P5 种类（与 520 的 CountCategory 同编号）：0=全部 / 1=载具 / 2=步兵 /
	//      3=飞行器 / 4=舰船 / 5=建筑。P6 填了科技类型时以科技类型为准。
	//   P6 科技类型：FA2 的科技类型下拉写的是【注册名】（如 MTNK），引擎 atoi
	//      后 Param6=0，故由 Hook 0x6DD77D 在加载期截获原始 token（与 521 的
	//      P5 截获同一套做法）；也接受纯数字（TechnoTypeClass::Array 序号）。
	//
	// 集成点（详见 Body.cpp）：
	//   - 动作分发：复用 UnitCounter 的 TriggerClass::FireActions (0x7265C0) 钩子，
	//     不额外占地址；
	//   - 跨场景清理：复用 TriggerTypeClass::LoadFromINIList (0x7275D0) 钩子；
	//   - 强制文本模式：复用 TActionClass::LoadFromINI (0x6DD602) 钩子；
	//   - P6 注册名截获：TActionClass::LoadFromINI 的 P6 atoi 调用点 (0x6DD77D)。
	// ===========================================================================
	namespace StateSnapshot
	{
		/// <summary>触发结果编号。</summary>
		enum ActionKind : int
		{
			Action_RecordState  = 527, // 记录状态
			Action_RestoreState = 528  // 回溯状态（同一槽第 1 次复原 / 第 2 次撤销复原）
		};

		/// <summary>筛选目标（P3 经 FA2 编号映射后的内部值）。</summary>
		enum FilterTarget : int
		{
			Filter_Enemy = 0,     // 触发所属方的敌人
			Filter_Ally = 1,      // 触发所属方及其盟友
			Filter_Specified = 2, // 指定所属方（P4）
			Filter_All = 3,       // 地图上全部所属方（未配置时的默认值）
			Filter_Self = 4       // 仅触发所属方自身
		};

		/// <summary>单位种类（P5，与 UnitCounter::CountCategory 同编号）。</summary>
		enum UnitCategory : int
		{
			Category_All = 0,      // 全部
			Category_Unit = 1,     // 载具（含舰船）
			Category_Infantry = 2, // 步兵
			Category_Aircraft = 3, // 飞行器
			Category_Naval = 4,    // 舰船（移动方式为浮渡的载具）
			Category_Building = 5  // 建筑
		};

		/// <summary>一个单位的快照（只存做"复原"必需的基本信息，不存指针链）。</summary>
		struct UnitSnapshot
		{
			TechnoTypeClass* Type = nullptr;  // 科技类型（同一场景内指针稳定）
			HouseClass* Owner = nullptr;      // 所属方
			CoordStruct Location = { 0, 0, 0 }; // 世界坐标
			int Health = 0;                   // 当前血量
			int MaxStrength = 0;              // 记录时的类型最大血量（复原时钳制用）
			float Veterancy = 0.0f;           // 老兵等级（0/1/2）
			int MissionKind = 5;              // Mission（5 = Guard），仅静止任务会重新套用
			unsigned short FacingRaw = 0;     // PrimaryFacing 的 BAM 原始值（0..65535）
			bool IsBuilding = false;          // 建筑（复原走同一 Unlimbo 路径，仅用于日志）
		};

		/// <summary>一个由 FA2 按名字注册的状态槽。</summary>
		struct Slot
		{
			std::vector<UnitSnapshot> Saved;    // 记录状态：快照
			std::vector<UnitSnapshot> Undo;     // 回溯状态：复原前被清除的现场单位
			bool Restored = false;              // 当前是否处于"已复原"状态（决定 528 的开关方向）
			bool HasUndo = false;               // Undo 是否有效
		};

		/// <summary>全部状态槽（仅存在于本 DLL 堆内，不跨 DLL 边界）。</summary>
		extern std::map<std::string, Slot> Slots;

		/// <summary>新场景开始时清空全部状态槽与截获的科技类型名。</summary>
		void ClearAll();

		/// <summary>处理触发动作 527/528（由 UnitCounter 的 FireActions 钩子转发）。</summary>
		void HandleAction(TActionClass* pAction, HouseClass* pHouse);

	} // namespace StateSnapshot

} // namespace FS
