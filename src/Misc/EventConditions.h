#pragma once

#include <YRpp.h>

class TEventClass;
class HouseClass;
class ObjectClass;
class TechnoClass;

// ===========================================================================
// 触发条件（事件）620 ~ 634 —— 数值型判定
//
// 与既有 607/608/609「单位数量判定」同一套集成方式（挂在 TriggerClass 事件求值
// 循环调用 HasOccured 的唯一调用点 0x726540），只是判定的对象不同：
//
//   620/621/622  击杀数（等于/大于/小于）
//                P1 = 目标所属方选择：-1 任意所属方 / -2 触发所属方 / >=0 国家索引
//                P2 = "N" 或 "N:种类"（种类 0全/1载/2步/3飞/4舰/5建，省略=全部）
//   626/627/628  军衔等级               P1=等级(0新兵/1老兵/2精英)
//   629/630/631  死亡数（己方损失）      P1=种类(同上) P2=N
//   632/633/634  耐久                   P1=耐久点数
//
// 623~625 旧版「击杀数·按目标所属方」已合并进 620~622：FA2 每条事件只有两个
// 参数位，"目标所属方 + 单位种类 + N" 三个维度折进两个槽 —— P1 是所属方下拉
// （含任意/触发/指定国家），P2 在数值后可跟 ":种类" 附带种类筛选（只在需要
// 同时限定种类时才写）。旧编号 623~625 不再写入 FAData 事件列表，代码里保留
// 旧求值分支，只为兼容已经保存过 623~625 的旧地图。
//
// 每个三元组的比较顺序固定：等于 / 大于 / 小于（事件编号 +0 / +1 / +2）。
//
// 作用域（"统计谁"）：
//   - 触发器【挂着标签到某个单位】时（HasOccured 的 Object 参数非空且是科技类），
//     620 统计该单位本身的击杀；
//   - 否则统计【触发所属方】的全部单位（pHouse 参数）。
//   军衔（626~628）与耐久（632~634）必须挂载到具体单位，未挂载直接判假。
//   死亡数（629~631）只统计触发所属方自身的损失。
//
// 参数来自引擎已解析的 TEventClass 字段：P1 → Value、P2 → String。
// FA2 侧 620~622 的 P1 参数类型为「目标所属方」（uiKind 4：国家列表 + -1 任意 +
// -2 触发，第三列引擎码 2），P2 为普通可编辑文本（引擎码 0）。地图 [Events] 行
// 即 `kind,2,P1,P2`（如 `620,2,-1,5:2`），与 607/608/609 完全一致，不需要改引擎
// 解析，也不需要改 FA2 写入格式。
//
// 击杀 / 死亡数据来源：TechnoClass::Destroyed(0x702D40)（ECX=被摧毁的科技对象，
// [esp+4]=ObjectClass* 击杀者，可能为空）。它与 RegisterKill(0x703230) 是两份
// 高度重复的实现、都会被各 vtable 指向，故只 hook 一处以免重复计数；选
// Destroyed 是因为它多给出击杀者对象，可做"按具体单位"的击杀统计。
// 在此累计一份自己的台账：按击杀方 / 按击杀方-目标所属方 / 按被击杀方所属方分类别记账。
// 台账随场景清理（OnScenarioClear）重置；读存档后从 0 重新开始统计。
// ===========================================================================
namespace FS
{
	namespace Conditions
	{
		/// <summary>条件事件编号（每三元组：等于 / 大于 / 小于）。</summary>
		enum ConditionEvent : int
		{
			Ev_Kill_Equal = 620,
			Ev_Kill_Greater = 621,
			Ev_Kill_Less = 622,

			// 旧版「击杀数·按目标所属方」：已并入 620~622，仅保留求值兼容旧地图
			Ev_KillLegacyByHouse_Equal = 623,
			Ev_KillLegacyByHouse_Greater = 624,
			Ev_KillLegacyByHouse_Less = 625,

			Ev_Rank_Equal = 626,
			Ev_Rank_Greater = 627,
			Ev_Rank_Less = 628,

			Ev_Loss_Equal = 629,
			Ev_Loss_Greater = 630,
			Ev_Loss_Less = 631,

			Ev_Health_Equal = 632,
			Ev_Health_Greater = 633,
			Ev_Health_Less = 634,

			Ev_First = Ev_Kill_Equal,
			Ev_Last = Ev_Health_Less
		};

		/// <summary>比较方式（由事件编号在同族内的偏移推导）。</summary>
		enum CompareOp : int
		{
			Op_Equal = 0,
			Op_Greater = 1,
			Op_Less = 2
		};

		/// <summary>击杀数 P1（目标所属方选择）的特殊值。</summary>
		enum HouseSelector : int
		{
			HouseSel_Any = -1,     // 任意所属方（不按被击杀者所属方过滤）
			HouseSel_Trigger = -2  // 触发所属方（只数被击杀者属于触发所属方的单位）
		};

		/// <summary>该事件编号是否属于本模块（620~634）。</summary>
		bool IsConditionEvent(int eventKind);

		/// <summary>求值：pHouse = 触发所属方，pObject = 触发器挂载的对象（可为空）。</summary>
		bool Evaluate(TEventClass* pEvent, HouseClass* pHouse, ObjectClass* pObject);

		/// <summary>击杀记账（由 0x702D40 Destroyed 的 hook 调用）。</summary>
		void OnTechnoKilled(TechnoClass* pVictim, HouseClass* pKillerHouse, TechnoClass* pKiller);

		/// <summary>场景切换时清空台账。</summary>
		void ResetAll();

	} // namespace Conditions
} // namespace FS
