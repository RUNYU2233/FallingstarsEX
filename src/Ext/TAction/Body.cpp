// 触发结果 527「记录状态」/ 528「回溯状态」—— 实现
//
// 设计要点（与 UnitCounter 的 520/521 保持同一套风格）：
//   · 状态槽 = FA2 在动作 P2 里写的【名字】，按名字散列保存，数量由地图决定
//     （上限 MaxSlots），等价于"FA2 额外注册的局部变量"，不占全局编号；
//   · 筛选条件与 520 同构：P3 目标（敌/己/盟/全/指定）+ P4 指定所属方 +
//     P5 单位种类 + P6 科技类型（注册名，可空 —— 填了就以科技类型为准）；
//   · 528 是【可撤销开关】：第 1 次 = 拍现场快照 → 清场 → 按记录快照重建；
//     第 2 次 = 清场 → 把现场快照重建回来。开关状态记在槽里（Slot::Restored）。
//   · 全部状态只活在 DLL 堆里，跨场景由 UnitCounter 的 LoadFromINIList 钩子
//     调用 ClearAll() 一并清空（科技类型注册名缓存同样清空，防 TActionClass*
//     指针跨场景失效）。
//
// 安全约定：
//   · 遍历 TechnoClass::Array 时只收集指针，不在循环里创建/删除（重建会追加
//     元素、删除会重排数组）；
//   · 删除前用 IsInArray 复核指针仍然存活 —— 运输载具 UnInit 会连带处理乘客，
//     乘客指针可能在我们收集之后就已失效；
//   · 复原坐标先取格子、再按地面高度钳制 Z，避免把单位埋到地形下面；
//   · 任一步失败只记录日志，不抛异常、不影响原版动作继续执行。

#include "Body.h"

#include <Core/Logging.h>
#include <Core/Macro.h>
#include <Core/Module.h>

#include <TechnoClass.h>
#include <TechnoTypeClass.h>
#include <UnitClass.h>
#include <InfantryClass.h>
#include <AircraftClass.h>
#include <BuildingClass.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <MapClass.h>
#include <CellClass.h>
#include <Unsorted.h>

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace FS
{
	namespace StateSnapshot
	{
		std::map<std::string, Slot> Slots;

		namespace
		{
			// -------------------------------------------------------------------
			// 上限与容量
			// -------------------------------------------------------------------
			/// <summary>状态槽数量上限（FA2 按名字注册，超出只记日志不再新建）。</summary>
			constexpr int MaxSlots = 64;

			/// <summary>单个槽一次记录的实体上限，防止误配（如"全部单位"）撑爆内存。
			/// 超出部分丢弃并记一条日志。</summary>
			constexpr int MaxUnitsPerSlot = 512;

			/// <summary>P2 字符串长度上限（TActionClass::Text 为 char[0x20]）。</summary>
			constexpr size_t MaxSlotNameLength = 0x1F;

			// -------------------------------------------------------------------
			// P6 科技类型注册名截获（与 521 的 P5 截获同一套做法）
			//
			// FA2 的科技类型下拉（参数类型 46）在 [Actions] 行里写的是【注册名】
			// （如 MTNK），引擎 TActionClass::LoadFromINI 用 atoi 转成 0 存进
			// Param6，注册名在加载期就丢了。这里在 0x6DD77D（P6 的 atoi 调用点）
			// 截获原始 token，按 TActionClass* 索引保存，HandleAction 时再解析。
			// -------------------------------------------------------------------
			std::map<TActionClass*, std::string> s_typeNames;

			/// <summary>归一化状态槽名：去首尾空白、转小写、截断；空名回退 "0"。</summary>
			std::string NormalizeSlotName(const char* raw)
			{
				std::string out;
				if (!raw)
					return "0";

				const char* p = raw;
				while (*p && std::isspace(static_cast<unsigned char>(*p)))
					++p;

				const char* end = p + std::strlen(p);
				while (end > p && std::isspace(static_cast<unsigned char>(end[-1])))
					--end;

				for (const char* q = p; q < end && out.size() < MaxSlotNameLength; ++q)
					out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*q))));

				if (out.empty())
					out = "0";
				return out;
			}

			/// <summary>纯数字 token（作者直接填了 Array 序号而不是注册名）。</summary>
			bool IsNumericToken(const char* s)
			{
				if (!s || !*s)
					return false;
				for (const char* p = s; *p; ++p)
					if (!std::isdigit(static_cast<unsigned char>(*p)))
						return false;
				return true;
			}

			/// <summary>按注册名在 TechnoTypeClass::Array 中查找科技类型。</summary>
			TechnoTypeClass* FindTechnoTypeByName(const char* name)
			{
				if (!name || !*name)
					return nullptr;
				for (int i = 0; i < TechnoTypeClass::Array.Count; ++i)
				{
					TechnoTypeClass* pType = TechnoTypeClass::Array.Items[i];
					if (pType && pType->ID && _stricmp(pType->ID, name) == 0)
						return pType;
				}
				return nullptr;
			}

			// -------------------------------------------------------------------
			// 筛选条件
			// -------------------------------------------------------------------
			struct Filter
			{
				HouseClass* TriggerOwner = nullptr; // 触发所属方（敌方/盟友/自身的基准）
				HouseClass* Specified = nullptr;    // 「指定所属方」解析结果
				int Target = Filter_All;            // FilterTarget
				int Category = Category_All;        // UnitCategory
				TechnoTypeClass* Type = nullptr;    // P6：非空时以科技类型为准
			};

			/// <summary>FA2 目标编号 → 内部枚举。FA2：0敌/1己/2盟/3全/4指定。
			/// 与 520 的 MapCountTarget 同编号；未配置/越界按「全部」处理（快照类动作
			/// 默认取全图更符合直觉，指定范围请显式选）。</summary>
			int MapTarget(int raw)
			{
				switch (raw)
				{
				case 0:  return Filter_Enemy;
				case 1:  return Filter_Ally;
				case 2:  return Filter_Ally;
				case 3:  return Filter_All;
				case 4:  return Filter_Specified;
				default: return Filter_All;
				}
			}

			/// <summary>按 HouseTypeClass 序号解析实际 HouseClass（与 520 一致：
			/// FA2 的"指定所属方"下拉按国家类型列出，其索引对应 HouseTypeClass::Array）。</summary>
			HouseClass* ResolveHouseByTypeIndex(int idx)
			{
				if (idx < 0 || idx >= HouseTypeClass::Array.Count)
					return nullptr;
				HouseTypeClass* pType = HouseTypeClass::Array.Items[idx];
				if (!pType)
					return nullptr;
				for (int i = 0; i < HouseClass::Array.Count; ++i)
				{
					HouseClass* pHouse = HouseClass::Array.Items[i];
					if (pHouse && pHouse->Type == pType)
						return pHouse;
				}
				return nullptr;
			}

			/// <summary>解析 P6 科技类型：优先用加载期截获的 token（注册名或数字序号），
			/// 截获失败时回退 Param6 数值索引（仅当 &gt; 0，避免 atoi("MTNK")=0 误命中
			/// Array[0]）。</summary>
			TechnoTypeClass* ResolveTechnoType(TActionClass* pAction)
			{
				const auto it = s_typeNames.find(pAction);
				if (it != s_typeNames.end() && !it->second.empty())
				{
					const std::string& token = it->second;
					if (IsNumericToken(token.c_str()))
					{
						const int idx = std::atoi(token.c_str());
						if (idx >= 0 && idx < TechnoTypeClass::Array.Count)
							return TechnoTypeClass::Array.Items[idx];
					}
					else if (TechnoTypeClass* pType = FindTechnoTypeByName(token.c_str()))
					{
						return pType;
					}
					FS_LOG("[FallingStars] StateSnapshot: P6 科技类型 \"%s\" 未找到（回退种类筛选）\n",
						token.c_str());
					return nullptr;
				}

				const int idx = pAction->Param6;
				if (idx > 0 && idx < TechnoTypeClass::Array.Count)
					return TechnoTypeClass::Array.Items[idx];
				return nullptr;
			}

			/// <summary>从动作参数构造筛选条件（527/528 共用同一套布局）。</summary>
			Filter ParseFilter(TActionClass* pAction, HouseClass* pHouse)
			{
				Filter f;
				f.TriggerOwner = pHouse;
				f.Target = MapTarget(pAction->Param3);

				if (f.Target == Filter_Specified)
					f.Specified = ResolveHouseByTypeIndex(pAction->Param4);

				f.Category = pAction->Param5;
				if (f.Category < Category_All || f.Category > Category_Building)
					f.Category = Category_All;

				f.Type = ResolveTechnoType(pAction);
				return f;
			}

			/// <summary>单位是否命中筛选条件（与 520 的统计口径一致：
			/// 跳过已死/幽灵单位，跳过建造动画中的建筑）。</summary>
			bool MatchesFilter(TechnoClass* pTechno, const Filter& f)
			{
				if (!pTechno || !pTechno->IsAlive || pTechno->InLimbo)
					return false;

				HouseClass* pOwner = pTechno->Owner;
				if (!pOwner)
					return false;

				if (pTechno->WhatAmI() == AbstractType::Building)
				{
					BuildingClass* pBuilding = static_cast<BuildingClass*>(pTechno);
					if (pBuilding->BState == static_cast<int>(BStateType::Construction))
						return false; // 建造中，尚未完工
				}

				// ---- 单位类型 / 种类 ----
				if (f.Type)
				{
					if (pTechno->GetTechnoType() != f.Type)
						return false;
				}
				else
				{
					switch (f.Category)
					{
					case Category_Unit:
						if (pTechno->WhatAmI() != AbstractType::Unit)
							return false;
						break;
					case Category_Infantry:
						if (pTechno->WhatAmI() != AbstractType::Infantry)
							return false;
						break;
					case Category_Aircraft:
						if (pTechno->WhatAmI() != AbstractType::Aircraft)
							return false;
						break;
					case Category_Naval:
						if (pTechno->WhatAmI() != AbstractType::Unit)
							return false;
						if (!pTechno->GetTechnoType()
							|| pTechno->GetTechnoType()->SpeedType != SpeedType::Float)
							return false;
						break;
					case Category_Building:
						if (pTechno->WhatAmI() != AbstractType::Building)
							return false;
						break;
					case Category_All:
					default:
						break;
					}
				}

				// ---- 所属方 ----
				if (!f.TriggerOwner)
					return true;

				switch (f.Target)
				{
				case Filter_Enemy:
					if (pOwner == f.TriggerOwner || f.TriggerOwner->IsAlliedWith(pOwner))
						return false;
					return true;
				case Filter_Ally:
					if (pOwner == f.TriggerOwner || f.TriggerOwner->IsAlliedWith(pOwner))
						return true;
					return false;
				case Filter_Specified:
					return f.Specified && pOwner == f.Specified;
				case Filter_Self:
					return pOwner == f.TriggerOwner;
				case Filter_All:
				default:
					return true;
				}
			}

			// -------------------------------------------------------------------
			// 快照 / 重建 / 清除
			// -------------------------------------------------------------------
			UnitSnapshot MakeSnapshot(TechnoClass* pTechno)
			{
				UnitSnapshot snap;
				snap.Type = pTechno->GetTechnoType();
				snap.Owner = pTechno->Owner;
				snap.Location = pTechno->GetCoords();
				snap.Health = pTechno->Health;
				snap.MaxStrength = snap.Type ? snap.Type->Strength : 0;
				snap.Veterancy = pTechno->Veterancy.Veterancy;
				snap.MissionKind = static_cast<int>(pTechno->GetCurrentMission());
				snap.FacingRaw = pTechno->PrimaryFacing.Current().Raw;
				snap.IsBuilding = (pTechno->WhatAmI() == AbstractType::Building);
				return snap;
			}

			/// <summary>收集当前地图上命中筛选条件的单位指针（只收集，不修改）。</summary>
			std::vector<TechnoClass*> CollectMatching(const Filter& f)
			{
				std::vector<TechnoClass*> list;
				for (int i = 0; i < TechnoClass::Array.Count; ++i)
				{
					TechnoClass* pTechno = TechnoClass::Array.Items[i];
					if (MatchesFilter(pTechno, f))
						list.push_back(pTechno);
				}
				return list;
			}

			/// <summary>指针是否仍在 TechnoClass::Array 里（删除会重排数组，
			/// 乘客可能被宿主 UnInit 连带清掉，删之前必须复核）。</summary>
			bool IsInArray(TechnoClass* pTechno)
			{
				if (!pTechno)
					return false;
				for (int i = 0; i < TechnoClass::Array.Count; ++i)
					if (TechnoClass::Array.Items[i] == pTechno)
						return true;
				return false;
			}

			/// <summary>按引擎惯例移除一个实体：Limbo → UnInit → GameDelete。
			/// 返回是否真的移除。</summary>
			bool RemoveTechno(TechnoClass* pTechno)
			{
				if (!IsInArray(pTechno))
					return false;
				if (!pTechno->InLimbo)
					pTechno->Limbo();
				pTechno->UnInit();
				GameDelete(pTechno);
				return true;
			}

			/// <summary>逐个移除列表里的单位，返回移除数量。</summary>
			int RemoveAll(const std::vector<TechnoClass*>& list)
			{
				int removed = 0;
				for (TechnoClass* pTechno : list)
					if (RemoveTechno(pTechno))
						++removed;
				return removed;
			}

			/// <summary>所属方是否仍在 HouseClass::Array 里（被移除的所属方不能再用来创建单位）。</summary>
			bool IsHouseInArray(HouseClass* pHouse)
			{
				if (!pHouse)
					return false;
				for (int i = 0; i < HouseClass::Array.Count; ++i)
					if (HouseClass::Array.Items[i] == pHouse)
						return true;
				return false;
			}

			/// <summary>按快照重建一个单位；失败返回 nullptr（不会留下半成品）。</summary>
			TechnoClass* SpawnOne(const UnitSnapshot& snap)
			{
				if (!snap.Type || !IsHouseInArray(snap.Owner))
					return nullptr;

				CoordStruct location = snap.Location;
				if (!MapClass::Instance.TryGetCellAt(CellClass::Coord2Cell(location)))
					return nullptr;

				// 贴地：记录时可能悬空（飞行器），也可能地形被改过 → 只抬不埋
				const int floor = MapClass::Instance.GetCellFloorHeight(location);
				if (location.Z < floor)
					location.Z = floor;

				ObjectClass* pObject = snap.Type->CreateObject(snap.Owner);
				if (!pObject)
					return nullptr;

				TechnoClass* pTechno = static_cast<TechnoClass*>(pObject);
				const DirStruct facing(snap.FacingRaw);

				// ScenarioInit 包裹 Unlimbo：与 Phobos/BattleFlag 的空投创建一致，
				// 避免落图瞬间被库存/电力/雷达等结算逻辑打断。
				++Unsorted::ScenarioInit;
				const bool ok = pTechno->Unlimbo(location, facing.GetDir());
				--Unsorted::ScenarioInit;

				if (!ok)
				{
					pTechno->UnInit();
					return nullptr;
				}

				// 血量（钳到类型最大血量；CreateObject 默认是满血）
				int health = snap.Health > 0 ? snap.Health : 1;
				if (snap.MaxStrength > 0 && health > snap.MaxStrength)
					health = snap.MaxStrength;
				if (snap.MaxStrength > 0 && health > snap.Type->Strength)
					health = snap.Type->Strength;
				pTechno->Health = health;
				pTechno->EstimatedHealth = health;

				// 老兵等级与朝向
				pTechno->Veterancy.Veterancy = snap.Veterancy;
				pTechno->PrimaryFacing.SetCurrent(facing);
				pTechno->PrimaryFacing.SetDesired(facing);

				// 任务：只恢复"原地待命"类，避免复原出来的单位自己跑掉
				//   （攻击/移动/采集等任务的 Target 没有快照，强行套用会乱跑）
				if (snap.MissionKind == static_cast<int>(Mission::Guard)
					|| snap.MissionKind == static_cast<int>(Mission::Sleep))
				{
					pTechno->QueueMission(static_cast<Mission>(snap.MissionKind), false);
				}

				return pTechno;
			}

			/// <summary>按快照列表重建，返回成功数量。</summary>
			int SpawnAll(const std::vector<UnitSnapshot>& list)
			{
				int spawned = 0;
				for (const UnitSnapshot& snap : list)
					if (SpawnOne(snap))
						++spawned;
				return spawned;
			}

			// -------------------------------------------------------------------
			// 527 记录状态 / 528 回溯状态
			// -------------------------------------------------------------------
			void RecordState(const Filter& f, const std::string& key)
			{
				auto it = Slots.find(key);
				if (it == Slots.end())
				{
					if (static_cast<int>(Slots.size()) >= MaxSlots)
					{
						FS_LOG("[FallingStars] StateSnapshot: 状态槽已达上限 %d，忽略 \"%s\"\n",
							MaxSlots, key.c_str());
						return;
					}
					it = Slots.emplace(key, Slot()).first;
				}

				Slot& slot = it->second;
				slot.Saved.clear();
				slot.Undo.clear();
				slot.Restored = false;
				slot.HasUndo = false;

				const std::vector<TechnoClass*> list = CollectMatching(f);
				const int limit = (static_cast<int>(list.size()) < MaxUnitsPerSlot)
					? static_cast<int>(list.size()) : MaxUnitsPerSlot;
				slot.Saved.reserve(static_cast<size_t>(limit));
				for (int i = 0; i < limit; ++i)
					slot.Saved.push_back(MakeSnapshot(list[static_cast<size_t>(i)]));

				FS_LOG("[FallingStars] StateSnapshot: 记录槽 \"%s\" 目标=%d 种类=%d 类型=%s -> %zu 个单位%s\n",
					key.c_str(), f.Target, f.Category, f.Type ? f.Type->ID : "(不限)",
					slot.Saved.size(),
					(static_cast<int>(list.size()) > limit) ? "（超出上限已截断）" : "");
			}

			void RestoreState(const Filter& f, const std::string& key)
			{
				auto it = Slots.find(key);
				if (it == Slots.end())
				{
					FS_LOG("[FallingStars] StateSnapshot: 回溯失败，状态槽 \"%s\" 尚未记录\n", key.c_str());
					return;
				}

				Slot& slot = it->second;

				// 现场：当前地图上符合条件的单位（先拍快照再清除，供"撤销复原"使用）
				const std::vector<TechnoClass*> current = CollectMatching(f);
				std::vector<UnitSnapshot> currentSnap;
				currentSnap.reserve(current.size());
				for (TechnoClass* pTechno : current)
					currentSnap.push_back(MakeSnapshot(pTechno));

				if (!slot.Restored)
				{
					// 第 1 次：保存现场 → 清场 → 按记录快照复原
					slot.Undo = std::move(currentSnap);
					slot.HasUndo = true;

					const int removed = RemoveAll(current);
					const int spawned = SpawnAll(slot.Saved);
					slot.Restored = true;

					FS_LOG("[FallingStars] StateSnapshot: 复原槽 \"%s\"：清除 %d，重建 %d（记录 %zu）\n",
						key.c_str(), removed, spawned, slot.Saved.size());
				}
				else
				{
					// 第 2 次：清掉上次复原出来的那批 → 把现场快照重建回来（撤销复原）
					const int removed = RemoveAll(current);
					const int spawned = slot.HasUndo ? SpawnAll(slot.Undo) : 0;

					slot.Restored = false;
					slot.HasUndo = false;
					slot.Undo.clear();

					FS_LOG("[FallingStars] StateSnapshot: 撤销复原槽 \"%s\"：清除 %d，还原 %d\n",
						key.c_str(), removed, spawned);
				}
			}

		} // namespace

		/// <summary>供 0x6DD77D 截获 hook 调用：保存 527/528 的 P6 原始 token。</summary>
		void CaptureTypeName(TActionClass* pAction, const char* name)
		{
			if (pAction && name && *name)
				s_typeNames[pAction] = name;
		}

		// -------------------------------------------------------------------
		// 对外接口
		// -------------------------------------------------------------------
		void ClearAll()
		{
			FS_LOG("[FallingStars] StateSnapshot: 清空全部状态槽 (场景加载) Slots=%zu typeNames=%zu\n",
				Slots.size(), s_typeNames.size());
			Slots.clear();
			s_typeNames.clear(); // 防 TActionClass* 指针跨场景失效
		}

		void HandleAction(TActionClass* pAction, HouseClass* pHouse)
		{
			if (!pAction)
				return;

			// 兼容「无所属方」的触发：以当前玩家作为筛选基准
			if (!pHouse)
				pHouse = HouseClass::CurrentPlayer;
			if (!pHouse)
				return;

			const int kind = static_cast<int>(pAction->ActionKind);
			if (kind != Action_RecordState && kind != Action_RestoreState)
				return;

			const std::string key = NormalizeSlotName(pAction->Text); // P2 = 状态槽名
			const Filter filter = ParseFilter(pAction, pHouse);

			if (kind == Action_RecordState)
				RecordState(filter, key);
			else
				RestoreState(filter, key);
		}

	} // namespace StateSnapshot
} // namespace FS

// ---------------------------------------------------------------------------
// Hook: TActionClass::LoadFromINI 默认路径 P6 的 atoi 调用点（0x6DD77D）
// —— 截获 527/528 的科技类型注册名（与 UnitCounter 的 0x6DD768 截获 521 的 P5
//    完全同一套做法：默认路径 0x6DD731 起顺序解析 P3→[+34]、P4→[+38]、
//    P5→[+3C]、P6→[+40]，P6 的 atoi 就在 0x6DD77D）。
//
// 入口时 [ESP+0] 正是 P6 的原始 token（0x6DD77C push eax 之后），EBP = this。
// 只对 527/528 捕获；其它动作 P6 是数值/无关，不处理（不影响原解析）。
// size=0x5：`call _atoi`（E8 rel32）完整指令，跳回 0x6DD782 继续。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x6DD77D, TActionClass_LoadFromINI_CaptureStateTypeName, 0x5)
{
	GET(TActionClass*, pAction, EBP);
	if (!pAction)
		return 0;

	const int kind = static_cast<int>(pAction->ActionKind);
	if (kind != FS::StateSnapshot::Action_RecordState
		&& kind != FS::StateSnapshot::Action_RestoreState)
	{
		return 0;
	}

	GET_STACK(char*, pToken, 0x0);
	if (pToken && *pToken)
	{
		FS_LOG("[FallingStars] StateSnapshot: 截获动作%d科技类型 pAction=%p 名=%s\n",
			kind, pAction, pToken);
		FS::StateSnapshot::CaptureTypeName(pAction, pToken);
	}

	return 0; // 执行被窃取的 call atoi 后继续原函数
}

// ---------------------------------------------------------------------------
// 模块自注册（免改中央注册表）
// ---------------------------------------------------------------------------
class StateSnapshotModule final : public FS::IModule
{
public:
	static StateSnapshotModule& Instance()
	{
		static StateSnapshotModule instance;
		return instance;
	}

	const char* Name() const override { return "StateSnapshot"; }

	void OnLoad() override
	{
		FS_LOG("[FallingStars] StateSnapshot module ready (Trigger Action 527/528: 记录状态 / 回溯状态).\n");
	}

	// 快照与 P6 注册名缓存里存着 TActionClass*，跨场景全部失效。
	void OnScenarioClear() override
	{
		FS::StateSnapshot::ClearAll();
	}
};

REGISTER_MODULE(StateSnapshotModule)

