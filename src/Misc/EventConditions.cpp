// 必须在引入 YRpp 头之前取消 windows.h 的 DrawText 宏（与 UnitCounter.cpp 同）。
#include <windows.h>
#undef DrawText

#include <Misc/EventConditions.h>
#include <Misc/UnitCounter.h>

#include <Core/Logging.h>
#include <Core/Macro.h>
#include <Core/Module.h>

#include <TriggerTypeClass.h>
#include <TEventClass.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <TechnoClass.h>
#include <UnitClass.h>
#include <InfantryClass.h>
#include <AircraftClass.h>
#include <BuildingClass.h>
#include <ObjectClass.h>

#include <array>
#include <cstdlib>
#include <map>

namespace FS
{
	namespace Conditions
	{
		// -------------------------------------------------------------------
		// 台账
		// -------------------------------------------------------------------
		namespace
		{
			constexpr int CatCount = 6; // 0=全部(汇总用) 1载具 2步兵 3飞行器 4舰船 5建筑

			// 每个击杀方一条：按类别的总击杀、按类别的损失、按目标所属方×类别的击杀
			struct HouseRecord
			{
				int Kills[CatCount] = { 0, 0, 0, 0, 0, 0 };
				int Losses[CatCount] = { 0, 0, 0, 0, 0, 0 };
				// 被击杀者所属方 → 各类别击杀数（下标 1..5；0 不用，查询时求和即可）
				std::map<HouseClass*, std::array<int, CatCount>> KillsOf;
			};

			// 每个单位一条：用于「触发器挂载在该单位上」的击杀统计
			struct UnitRecord
			{
				DWORD UniqueId = 0;                 // 防指针复用：新建对象 UniqueID 必然不同
				int Kills[CatCount] = { 0, 0, 0, 0, 0, 0 };
				std::map<HouseClass*, std::array<int, CatCount>> KillsOf;
			};

			std::map<HouseClass*, HouseRecord> s_houses;
			std::map<TechnoClass*, UnitRecord> s_units;

			// -------------------------------------------------------------------
			// 小工具
			// -------------------------------------------------------------------

			// 单位种类（与动作 520 的 CountCategory 完全一致）
			int CategoryOf(TechnoClass* pTechno)
			{
				if (!pTechno)
					return 0;

				switch (pTechno->WhatAmI())
				{
				case AbstractType::Infantry:
					return UnitCounter::Category_Infantry;
				case AbstractType::Aircraft:
					return UnitCounter::Category_Aircraft;
				case AbstractType::Building:
					return UnitCounter::Category_Building;
				case AbstractType::Unit:
				{
					TechnoTypeClass* pType = pTechno->GetTechnoType();
					if (pType && pType->SpeedType == SpeedType::Float)
						return UnitCounter::Category_Naval;
					return UnitCounter::Category_Unit;
				}
				default:
					return 0;
				}
			}

			bool IsTechnoObject(ObjectClass* pObject)
			{
				if (!pObject)
					return false;
				switch (pObject->WhatAmI())
				{
				case AbstractType::Infantry:
				case AbstractType::Unit:
				case AbstractType::Aircraft:
				case AbstractType::Building:
					return true;
				default:
					return false;
				}
			}

			// FA2 的所属方下拉按【国家类型】排列，存的是 HouseTypeClass::Array 索引；
			// 与 HouseClass::FindByIndex 的槽位语义不同（同 UnitCounter 的处理）。
			HouseClass* ResolveHouseByTypeIndex(int index)
			{
				if (index < 0 || index >= HouseTypeClass::Array.Count)
					return nullptr;

				HouseTypeClass* pType = HouseTypeClass::Array.Items[index];
				if (!pType)
					return nullptr;

				for (int i = 0; i < HouseClass::Array.Count; ++i)
				{
					HouseClass* pCand = HouseClass::Array.Items[i];
					if (pCand && pCand->Type == pType)
						return pCand;
				}
				return nullptr;
			}

			int SumCategory(const int* counts, int category)
			{
				if (!counts)
					return 0;
				if (category <= UnitCounter::Category_All || category >= CatCount)
				{
					int sum = 0;
					for (int i = 1; i < CatCount; ++i)
						sum += counts[i];
					return sum;
				}
				return counts[category];
			}

			// P2 文本解析："N" 或 "N:种类"（也容忍 '/' '|' 作分隔符）。
			// 省略种类 = 0（全部）。格式非法 / 种类越界 → false（判假，避免静默当成"全部"）。
			bool ParseKillCount(const char* text, int& outTarget, int& outCategory)
			{
				if (!text)
					return false;
				const char* p = text;
				while (*p == ' ' || *p == '\t')
					++p;

				char* end = nullptr;
				const long n = std::strtol(p, &end, 10);
				if (end == p)
					return false;
				while (*end == ' ' || *end == '\t')
					++end;

				int category = 0; // 0 = 全部 / 不限种类
				if (*end != '\0')
				{
					if (*end != ':' && *end != '/' && *end != '|')
						return false;
					++end;
					while (*end == ' ' || *end == '\t')
						++end;

					char* catEnd = nullptr;
					const long c = std::strtol(end, &catEnd, 10);
					if (catEnd == end)
						return false;
					while (*catEnd == ' ' || *catEnd == '\t')
						++catEnd;
					if (*catEnd != '\0')
						return false;
					if (c < 0 || c >= CatCount)
						return false;
					category = static_cast<int>(c);
				}

				outTarget = static_cast<int>(n);
				outCategory = category;
				return true;
			}

			bool Compare(int value, int target, int op)
			{
				switch (op)
				{
				case Op_Equal:   return value == target;
				case Op_Greater: return value > target;
				case Op_Less:    return value < target;
				default:         return false;
				}
			}

			// 取得（必要时创建）单位的击杀记录；UniqueID 不匹配说明指针被复用，重置。
			UnitRecord& UnitRecordOf(TechnoClass* pTechno)
			{
				UnitRecord& rec = s_units[pTechno];
				if (rec.UniqueId != pTechno->UniqueID)
				{
					rec = UnitRecord();
					rec.UniqueId = pTechno->UniqueID;
				}
				return rec;
			}

			bool ValidRecord(const UnitRecord& rec, TechnoClass* pTechno)
			{
				return rec.UniqueId == pTechno->UniqueID;
			}

			// 记一次击杀：总数 + 按被击杀者所属方×种类
			template <typename TRecord>
			void CreditKill(TRecord& rec, HouseClass* pVictimHouse, int victimCat)
			{
				if (victimCat <= 0 || victimCat >= CatCount)
					return;
				++rec.Kills[victimCat];
				if (pVictimHouse)
					++rec.KillsOf[pVictimHouse][victimCat];
			}

			// 取一条记录里的击杀数：pFilterHouse 为空 = 任意所属方（用总数）；
			// 否则查 KillsOf[目标所属方]，category 0 = 汇总全部种类。
			template <typename TRecord>
			int CountKills(const TRecord* pRec, HouseClass* pFilterHouse, int category)
			{
				if (!pRec)
					return 0;
				if (!pFilterHouse)
					return SumCategory(pRec->Kills, category);
				auto it = pRec->KillsOf.find(pFilterHouse);
				if (it == pRec->KillsOf.end())
					return 0;
				return SumCategory(it->second.data(), category);
			}
		} // namespace

		// -------------------------------------------------------------------
		// 击杀记账
		//   引擎 0x702D40 = TechnoClass::Destroyed(ObjectClass* Killer)
		//   ECX = 被摧毁的科技对象，[esp+4] = 击杀者对象（可能为空/非科技类）。
		//   各派生类的虚表槽位都指向同一个实现（.rdata 里 5 处数据引用均为它），
		//   所以单点挂钩即可覆盖载具 / 步兵 / 飞行器 / 建筑。
		// -------------------------------------------------------------------
		void OnTechnoKilled(TechnoClass* pVictim, HouseClass* pKillerHouse, TechnoClass* pKiller)
		{
			if (!pVictim)
				return;

			const int victimCat = CategoryOf(pVictim);
			HouseClass* pVictimHouse = pVictim->Owner;

			// ---- 击杀方记账 ----
			if (pKillerHouse)
			{
				CreditKill(s_houses[pKillerHouse], pVictimHouse, victimCat);

				if (pKiller && pKiller != pVictim)
					CreditKill(UnitRecordOf(pKiller), pVictimHouse, victimCat);
			}

			// ---- 被击杀方记账（死亡数）----
			if (pVictimHouse && victimCat > 0 && victimCat < CatCount)
				++s_houses[pVictimHouse].Losses[victimCat];
		}

		void ResetAll()
		{
			s_houses.clear();
			s_units.clear();
		}

		bool IsConditionEvent(int eventKind)
		{
			return eventKind >= Ev_First && eventKind <= Ev_Last;
		}

		// -------------------------------------------------------------------
		// 求值
		// -------------------------------------------------------------------
		bool Evaluate(TEventClass* pEvent, HouseClass* pHouse, ObjectClass* pObject)
		{
			if (!pEvent)
				return false;

			const int kind = static_cast<int>(pEvent->EventKind);
			const int p1 = pEvent->Value;
			const int p2 = (pEvent->String[0] ? atoi(pEvent->String) : 0);

			TechnoClass* pTechno = IsTechnoObject(pObject) ? static_cast<TechnoClass*>(pObject) : nullptr;

			// 默认统计对象：挂着标签的单位优先，否则用触发所属方
			HouseClass* pOwner = pHouse ? pHouse : HouseClass::CurrentPlayer;

			int value = 0;
			int target = 0;
			int op = Op_Equal;
			int category = 0;

			if (kind >= Ev_Kill_Equal && kind <= Ev_Kill_Less)
			{
				// 620/621/622：击杀数
				//   P1 = 目标所属方（-1 任意 / -2 触发所属方 / >=0 国家索引）
				//   P2 = "N" 或 "N:种类"
				op = kind - Ev_Kill_Equal;

				int killTarget = 0;
				int killCategory = 0;
				if (!ParseKillCount(pEvent->String, killTarget, killCategory))
					return false;
				target = killTarget;
				category = killCategory;

				HouseClass* pFilterHouse = nullptr;
				if (p1 == HouseSel_Any)
				{
					// 任意所属方：pFilterHouse 保持为空（不按被击杀者所属方过滤）
				}
				else if (p1 == HouseSel_Trigger)
				{
					pFilterHouse = pHouse;
					if (!pFilterHouse)
						return false; // 触发所属方无效 → 判假
				}
				else if (p1 >= 0)
				{
					pFilterHouse = ResolveHouseByTypeIndex(p1);
					if (!pFilterHouse)
						return false; // 目标所属方无效 → 判假（避免"永远成立"）
				}
				else
				{
					return false; // 未知的负数选择码
				}

				if (pTechno)
				{
					auto it = s_units.find(pTechno);
					if (it != s_units.end() && ValidRecord(it->second, pTechno))
						value = CountKills(&it->second, pFilterHouse, category);
				}
				else if (pOwner)
				{
					auto it = s_houses.find(pOwner);
					if (it != s_houses.end())
						value = CountKills(&it->second, pFilterHouse, category);
				}
			}
			else if (kind >= Ev_KillLegacyByHouse_Equal && kind <= Ev_KillLegacyByHouse_Less)
			{
				// 旧版 623/624/625：P1=目标所属方索引，P2=N（不分种类）。
				// 已并入 620~622，仅保留求值以兼容旧地图。
				op = kind - Ev_KillLegacyByHouse_Equal;
				target = p2;

				HouseClass* pTargetHouse = ResolveHouseByTypeIndex(p1);
				if (!pTargetHouse)
					return false; // 目标所属方无效 → 判假

				if (pTechno)
				{
					auto it = s_units.find(pTechno);
					if (it != s_units.end() && ValidRecord(it->second, pTechno))
						value = CountKills(&it->second, pTargetHouse, UnitCounter::Category_All);
				}
				else if (pOwner)
				{
					auto it = s_houses.find(pOwner);
					if (it != s_houses.end())
						value = CountKills(&it->second, pTargetHouse, UnitCounter::Category_All);
				}
			}
			else if (kind >= Ev_Rank_Equal && kind <= Ev_Rank_Less)
			{
				// 626/627/628：军衔等级（必须挂载到单位）
				if (!pTechno)
					return false;

				op = kind - Ev_Rank_Equal;
				target = p1;                                   // P1 = 等级 0/1/2
				value = static_cast<int>(pTechno->Veterancy.GetRemainingLevel());
			}
			else if (kind >= Ev_Loss_Equal && kind <= Ev_Loss_Less)
			{
				// 629/630/631：死亡数（触发所属方自身的损失，按种类）
				if (!pOwner)
					return false;

				op = kind - Ev_Loss_Equal;
				target = p2;
				category = p1;
				auto it = s_houses.find(pOwner);
				if (it != s_houses.end())
					value = SumCategory(it->second.Losses, p1);
			}
			else if (kind >= Ev_Health_Equal && kind <= Ev_Health_Less)
			{
				// 632/633/634：耐久（必须挂载到单位）
				if (!pTechno)
					return false;

				op = kind - Ev_Health_Equal;
				target = p1;                                   // P1 = 耐久点数
				value = pTechno->Health;
			}
			else
			{
				return false;
			}

			const bool result = Compare(value, target, op);

			FS_LOG("[FallingStars] Condition: kind=%d value=%d target=%d category=%d op=%d attached=%p house=%p => %s\n",
				kind, value, target, category, op, pTechno, pOwner, result ? "TRUE" : "FALSE");
			return result;
		}

	} // namespace Conditions
} // namespace FS

// ---------------------------------------------------------------------------
// Hook：击杀 / 损失记账
//   0x702D40 = TechnoClass::Destroyed(ObjectClass* Killer)
//   size=5：`51 55 56 8B F1`（push ecx / push ebp / push esi / mov esi,ecx）
//   入口 ESP 布局：[esp]=返回地址，[esp+4]=Killer（ObjectClass*）
// 说明：Destroyed 与 RegisterKill(0x703230) 是两份内容高度重复的实现，二者都会
//   给击杀方加分，同时挂两个会导致重复计数，因此只挂 Destroyed —— 它多给一个
//   击杀者对象，正好用来做"挂载到具体单位"的击杀统计。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x702D40, TechnoClass_Destroyed_KillLedger, 0x5)
{
	GET(TechnoClass*, pVictim, ECX);
	GET_STACK(ObjectClass*, pKillerObj, 0x4);

	HouseClass* pKillerHouse = nullptr;
	TechnoClass* pKiller = nullptr;
	if (FS::Conditions::IsTechnoObject(pKillerObj))
	{
		pKiller = static_cast<TechnoClass*>(pKillerObj);
		pKillerHouse = pKiller->Owner;
	}

	FS::Conditions::OnTechnoKilled(pVictim, pKillerHouse, pKiller);
	return 0;
}

// ---------------------------------------------------------------------------
// 模块注册：场景切换时清空台账
// ---------------------------------------------------------------------------
class EventConditionsModule final : public FS::IModule
{
public:
	static EventConditionsModule& Instance()
	{
		static EventConditionsModule instance;
		return instance;
	}

	const char* Name() const override { return "EventConditions"; }

	void OnLoad() override
	{
		FS_LOG("[FallingStars] EventConditions module ready (Event 620-634).\n");
	}

	void OnScenarioClear() override
	{
		FS::Conditions::ResetAll();
	}
};

REGISTER_MODULE(EventConditionsModule)
