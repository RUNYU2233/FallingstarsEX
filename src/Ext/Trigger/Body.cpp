// ---------------------------------------------------------------------------
// MultiTrigger —— 一个标签挂多条触发
//
// 完整动机见 Body.h。这里只列三处必须遵守的约束：
//
//   1) 触发字段的解析位置是 0x6E6137（`call 0x727AA0`，5 字节）。0x727AA0 不是
//      纯查找，而是 GetInstanceByName：名字不是 none 时，查触发器类型数组，
//      查不到就 new 一个空的。原版就这个行为，必须沿用，否则"地图里写了未定义
//      触发名"的地图会出现行为差异。
//
//   2) 附加触发【不能】塞进 TagTypeClass::FirstTrigger 链。那根链是
//      TriggerTypeClass::NextTrigger(+0xA8) 串起来的，而 TriggerTypeClass 是
//      【按名字单例】的 —— 同一个触发名被两个标签引用时，改写 NextTrigger 会让
//      两条链交叉，TagClass 构造时遍历会死循环。所以附加触发只记在 DLL 侧，
//      到 TagClass 构造时再各自实例化成 TriggerClass。
//
//   3) TriggerClass 必须用引擎的 operator new(0x7C8E17) 分配，用引擎的构造
//      0x725FA0 初始化 —— 它最终由引擎 delete 释放，跨堆释放必崩。
//
// 本文件不用 <sstream>：DLL 是 /EHs-（无异常）编译，stringstream 会引入异常
// 展开路径（C4530）。配置解析改成逐行 string_view 扫描。
// ---------------------------------------------------------------------------
#include <windows.h>
#undef DrawText

#include "Body.h"
#include "EventLogic.h"

#include <YRpp.h>
#include <CCINIClass.h>
#include <TagClass.h>
#include <TagTypeClass.h>
#include <TriggerClass.h>
#include <TriggerTypeClass.h>
#include <ObjectClass.h>
#include <Core/Macro.h>
#include <Core/Logging.h>
#include <Core/Module.h>

#include <map>
#include <set>
#include <vector>
#include <string>
#include <string_view>
#include <utility>
#include <cstring>

namespace FS
{
	namespace MultiTrigger
	{
		bool Enabled = true;

		namespace
		{
			using SV = std::string_view;

			// 单行触发数量上限。正常地图最多几条，32 足够；超出的忽略。
			constexpr int kMaxTriggersPerTag = 32;

			// TagType -> 附加触发（第 1 条仍在引擎的 +0xA0，这里只放第 2 条起）。
			// 每次 Read_INI 都会覆盖或擦除该键，所以重开地图时地址复用不会残留。
			std::map<TagTypeClass*, std::vector<TriggerTypeClass*>> s_extra;

			bool s_bLoaded = false;

			// -------------------------------------------------------------------
			// 字符串小工具
			// -------------------------------------------------------------------
			inline char Lower(char c)
			{
				return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
			}

			bool IEquals(SV a, const char* b)
			{
				if (!b)
					return false;
				size_t i = 0;
				for (; i < a.size() && b[i]; ++i)
				{
					if (Lower(a[i]) != Lower(b[i]))
						return false;
				}
				return i == a.size() && b[i] == '\0';
			}

			SV Trim(SV s)
			{
				while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
					s.remove_prefix(1);
				while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
					s.remove_suffix(1);
				return s;
			}

			bool ParseBool(SV v, bool def)
			{
				if (v.empty())
					return def;
				if (IEquals(v, "yes") || IEquals(v, "true") || IEquals(v, "on") || IEquals(v, "1"))
					return true;
				if (IEquals(v, "no") || IEquals(v, "false") || IEquals(v, "off") || IEquals(v, "0"))
					return false;
				return def;
			}

			// -------------------------------------------------------------------
			// 引擎原语
			// -------------------------------------------------------------------

			/// <summary>
			/// 0x727AA0 —— TriggerTypeClass::GetInstanceByName(const char*)。
			/// 字符串走 ECX（__fastcall）；名字为 "none" 类时返回 nullptr；
			/// 找不到同名类型就 new 一个 0xB4 字节的空触发类型并注册进数组。
			/// </summary>
			TriggerTypeClass* GetTriggerType(char* pName)
			{
				using Fn = TriggerTypeClass* (__fastcall*)(char*);
				return reinterpret_cast<Fn>(0x727AA0)(pName);
			}

			/// <summary>0x7C8E17 —— 引擎 operator new（cdecl(size)），引擎堆。</summary>
			void* EngineAlloc(size_t size)
			{
				using Fn = void* (__cdecl*)(size_t);
				return reinterpret_cast<Fn>(0x7C8E17)(size);
			}

			/// <summary>0x7C9CC2 —— CRT strtok。和引擎共享同一份全局游标，必须用它。</summary>
			char* StrTok(char* pStr, const char* pDelim)
			{
				using Fn = char* (__cdecl*)(char*, const char*);
				return reinterpret_cast<Fn>(0x7C9CC2)(pStr, pDelim);
			}

			/// <summary>new 一个 TriggerClass 实例（0x48 字节 + 0x725FA0 构造）。</summary>
			TriggerClass* NewTriggerInstance(TriggerTypeClass* pType)
			{
				void* pMem = EngineAlloc(0x48);
				if (!pMem)
					return nullptr;
				using CtorFn = TriggerClass* (__thiscall*)(void*, TriggerTypeClass*);
				return reinterpret_cast<CtorFn>(0x725FA0)(pMem, pType);
			}

			/// <summary>实例链上是否已经有该 TriggerType（防重复执行）。</summary>
			bool HasTriggerType(TagClass* pTag, const TriggerTypeClass* pTT)
			{
				for (TriggerClass* p = pTag->FirstTrigger; p; p = p->NextTrigger)
				{
					if (p->Type == pTT)
						return true;
				}
				return false;
			}

			// -------------------------------------------------------------------
			// 文件读取
			// -------------------------------------------------------------------
			std::string GetGameDir()
			{
				char buf[MAX_PATH] = {};
				const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
				if (n == 0 || n >= MAX_PATH)
					return {};
				std::string s(buf, n);
				const size_t pos = s.find_last_of("\\/");
				if (pos != std::string::npos)
					s.resize(pos + 1);
				return s;
			}

			bool ReadWholeFile(const std::string& path, std::string& out)
			{
				HANDLE h = CreateFileA(path.c_str(), GENERIC_READ,
					FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
					OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (h == INVALID_HANDLE_VALUE)
					return false;

				LARGE_INTEGER size{};
				if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0
					|| size.QuadPart > (1 << 20))
				{
					CloseHandle(h);
					return false;
				}

				out.resize(static_cast<size_t>(size.QuadPart));
				DWORD read = 0;
				const BOOL ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
				CloseHandle(h);
				if (!ok)
					return false;
				out.resize(read);
				return true;
			}

			void ParseConfig(const char* pData, size_t size)
			{
				SV text(pData, size);

				if (text.size() >= 3
					&& static_cast<unsigned char>(text[0]) == 0xEF
					&& static_cast<unsigned char>(text[1]) == 0xBB
					&& static_cast<unsigned char>(text[2]) == 0xBF)
				{
					text.remove_prefix(3);
				}

				bool inSection = false;

				while (!text.empty())
				{
					const size_t nl = text.find('\n');
					SV line = (nl == SV::npos) ? text : text.substr(0, nl);
					text.remove_prefix((nl == SV::npos) ? text.size() : nl + 1);

					if (!line.empty() && line.back() == '\r')
						line.remove_suffix(1);

					const size_t semi = line.find(';');
					if (semi != SV::npos)
						line = line.substr(0, semi);

					line = Trim(line);
					if (line.empty())
						continue;

					if (line.front() == '[')
					{
						const size_t close = line.find(']');
						const SV name = Trim(close == SV::npos
							? line.substr(1)
							: line.substr(1, close - 1));
						// 兼容旧名 [MultiTag]
						inSection = IEquals(name, "MultiTrigger") || IEquals(name, "MultiTag");
						continue;
					}

					if (!inSection)
						continue;

					const size_t eq = line.find('=');
					if (eq == SV::npos)
						continue;

					const SV key = Trim(line.substr(0, eq));
					const SV val = Trim(line.substr(eq + 1));
					if (key.empty())
						continue;

					if (IEquals(key, "Enable") || IEquals(key, "Enabled"))
					{
						Enabled = ParseBool(val, Enabled);
					}
					else if (IEquals(key, "ForcePersistent"))
					{
						// 旧开关，已废弃：改写持久性会导致 Persistent 分支不禁用
						// 命中的触发，进而无限触发。现在改为保留原持久性 + 不摘标签。
						FS_LOG("[FallingStars] MultiTrigger: ForcePersistent 已废弃并被忽略"
							"（改为保留地图里的持久性，只拦掉摘标签/删标签）\n");
					}
				}
			}
		} // anonymous namespace

		// -----------------------------------------------------------------------
		// 对外接口
		// -----------------------------------------------------------------------
		void LoadConfig()
		{
			if (s_bLoaded)
				return;
			s_bLoaded = true;

			Enabled = true;

			const std::string dir = GetGameDir();
			if (dir.empty())
			{
				FS_LOG("[FallingStars] MultiTrigger: 取不到游戏目录，用默认配置\n");
				return;
			}

			std::string text;
			if (!ReadWholeFile(dir + "FallingStars.ini", text))
			{
				FS_LOG("[FallingStars] MultiTrigger: 未找到 FallingStars.ini，用默认配置"
					"（地图 [Tags] 行仍可写多个触发）\n");
				return;
			}

			ParseConfig(text.data(), text.size());
			DumpConfig();
		}

		void DumpConfig()
		{
			FS_LOG("[FallingStars] MultiTrigger: Enable=%d（多触发标签保留原持久性，不走摘除/删除）\n",
				Enabled ? 1 : 0);
		}

		// -----------------------------------------------------------------------
		// 记录 / 追加
		// -----------------------------------------------------------------------
		namespace
		{
			/// <summary>hook A 调用：把某 TagType 的附加触发记下来（第 2 条起）。</summary>
			void NoteExtra(TagTypeClass* pType, std::vector<TriggerTypeClass*>&& extra)
			{
				if (extra.empty())
				{
					s_extra.erase(pType);
					return;
				}

				// 不改写 Persistence。Volatile/SemiPersistant 的"摘标签/删标签"
				// 由下面两个 hook 在 RaiseEvent 收尾处拦掉，命中触发仍然由引擎
				// 自己的 0x726720 置为禁用 —— 这才是真正的"每条只执行一次"。
				const int per = static_cast<int>(pType->Persistence);

				s_extra[pType] = std::move(extra);

				FS_LOG("[FallingStars] MultiTrigger: 标签 \"%s\"(%s) 共 %d 条触发"
					"（1 条原生 + %d 条附加），Persistence=%d（保持地图原值）\n",
					pType->Name, pType->ID, static_cast<int>(extra.size()) + 1,
					static_cast<int>(extra.size()), per);
			}

			/// <summary>hook B 调用：把附加触发实例化后接到 TagClass 实例链尾。</summary>
			void AppendExtraTriggers(TagClass* pTag)
			{
				if (!Enabled || !pTag || !pTag->Type)
					return;

				const auto it = s_extra.find(pTag->Type);
				if (it == s_extra.end() || it->second.empty())
					return;

				TriggerClass** ppTail = &pTag->FirstTrigger;
				while (*ppTail)
					ppTail = &(*ppTail)->NextTrigger;

				int added = 0;
				for (TriggerTypeClass* pTT : it->second)
				{
					if (!pTT || HasTriggerType(pTag, pTT))
						continue;

					TriggerClass* pTrig = NewTriggerInstance(pTT);
					if (!pTrig)
						break;

					pTrig->NextTrigger = nullptr;
					*ppTail = pTrig;
					ppTail = &pTrig->NextTrigger;
					++added;
				}

				if (added != static_cast<int>(it->second.size()))
				{
					FS_LOG("[FallingStars] MultiTrigger: 标签 \"%s\" 附加触发 %d 条中只装上 %d 条"
						"（重复或分配失败）\n", pTag->Type->Name,
						static_cast<int>(it->second.size()), added);
				}
			}
		} // anonymous namespace

		// -----------------------------------------------------------------------
		// 收尾保护（RaiseEvent 0x6E53A0 的两个 hook 共用判定）
		// -----------------------------------------------------------------------
		bool IsMultiTriggerTag(const TagClass* pTag)
		{
			if (!pTag || !pTag->Type)
				return false;

			const auto it = s_extra.find(const_cast<TagTypeClass*>(pTag->Type));
			return it != s_extra.end() && !it->second.empty();
		}

		/// <summary>链上还有没有"没被消费"的触发（Destroyed == false）。</summary>
		bool HasPendingTrigger(const TagClass* pTag)
		{
			for (const TriggerClass* p = pTag->FirstTrigger; p; p = p->NextTrigger)
			{
				if (!p->HasBeenDestroyed())
					return true;
			}
			return false;
		}

		bool ShouldKeepTagAlive(const TagClass* pTag)
		{
			if (!Enabled || !IsMultiTriggerTag(pTag))
				return false;

			// Persistent(2) 的收尾分支本来就什么都不做，不需要拦。
			// 只有 Volatile(0) / SemiPersistant(1) 会走到 SetTag(0) + 删除标签。
			if (pTag->Type->Persistence == TriggerPersistence::Persistent)
				return false;

			// SemiPersistant(1) 的"全员满足"完全依赖 InstanceCount 递减，而那个
			// 递减是 SetTag(0) 的副作用（0x5F5B50 里的 dec [tag+0x2C]）。Hook C
			// 恰恰跳过 SetTag(0)，拦下来计数就永远不降，永远等不到 ==1 ——
			// 表现为"多触发标签 + 重复类型 1 一次都不触发"。交回原版语义。
			if (pTag->Type->Persistence == TriggerPersistence::SemiPersistant)
				return false;

			// 关键：只在"还有触发没跑"时保活。
			// 命中过的那条此刻已经被 0x726720 置了 Destroyed(+0x30)，
			// 所以这里数的是真正还没执行的那些。全部消费完（或链已空）
			// 就放开，让引擎按原版把标签从单位上摘掉并销毁 —— 也就是
			// 地图里写的"单次"仍然会在最后一条跑完后生效，不会变成永久标签。
			return HasPendingTrigger(pTag);
		}

		// -----------------------------------------------------------------------
		// 事件级 OR（[Tags] 行里的 @or）
		//
		// 引擎的 TriggerClass::RegisterEvent（0x7264C0）在遍历事件链时只维护
		// 一个字节的判定标志（入口 ESP-1）：
		//
		//   0x7264E2  mov byte [esp+0x0F], 1   ; 初始 true（此时 4 个 push）
		//   0x726549  mov [esp+0x13], al       ; 某条事件判假 → 清 0（此时 5 个 push）
		//   0x726591  mov al, [esp+0x13]       ; 取出来决定要不要 ResetTimers
		//   0x7265A9  mov al, [esp+0x0F]       ; 同一字节 → 作为返回值
		//
		// 三条指令读写的都是 ESP-1 这一个字节，所以"全部成立"这件事在引擎里
		// 只体现为它。要变成"任一成立"，不必重写 60 个事件判定 —— 只要在事件
		// 成立的那一刻记下序号，在出口把返回值换掉即可：
		//
		//   0x726564（成立路径必经）→ 记 Held |= 1 << 序号
		//   0x726591 / 0x7265A9    → 返回值 = (Held != 0)
		//
		// 两个出口都要写：0x726591 的值决定是否调用 0x726400 ResetTimers
		// （重置流逝时间/随机延迟的计时器），0x7265A9 的值才是真正的返回值。
		//
		// 状态只在一次遍历内有效，出口处即清空；非 @or 触发完全不进这套逻辑。
		// -----------------------------------------------------------------------
		namespace
		{
			// 按触发类型记，不按标签实例：同一个触发名被两个标签引用时共用一份声明。
			std::set<TriggerTypeClass*> s_eventOr;

			// 事件级布尔表达式：触发 ID（[Triggers]/[Events] 的 8 位键）-> 表达式。
			// 键必须用字符串：读入发生在 TriggerTypeClass::LoadFromINIList 的入口
			// （0x7275D0），此刻类型数组还是空的，指针无从谈起；而类型构造时
			// AbstractTypeClass(0x410800) 就是把这个键原样写进 Type->ID(+0x24)，
			// 所以两边字符串必然一致（反汇编见文档）。
			std::map<std::string, FS::EventLogic::Expr> s_eventLogic;

			// 每次求值都去比字符串太浪费：按类型指针缓存一次查找结果。
			// 换图时连同 s_eventLogic 一起清空，不会有悬空指针被复用。
			std::map<const TriggerTypeClass*, const FS::EventLogic::Expr*> s_eventLogicCache;

			struct EventOrPass
			{
				const TriggerClass* pTrigger = nullptr;
				DWORD Held = 0;
				bool Active = false;
			};

			EventOrPass s_eventOrPass;
		}

		void MarkEventOrType(TriggerTypeClass* pType, bool on)
		{
			if (!pType)
				return;

			if (on)
				s_eventOr.insert(pType);
			else
				s_eventOr.erase(pType);
		}

		bool IsEventOrType(const TriggerTypeClass* pType)
		{
			return pType && s_eventOr.find(const_cast<TriggerTypeClass*>(pType)) != s_eventOr.end();
		}

		/// <summary>RegisterEvent 里"事件成立"的那一刻被调用（0x726564）。</summary>
		/// <remarks>
		/// 无条件记录，不再按 @or 过滤：事件级表达式同样需要这一遍的掩码。
		/// 代价是每个触发每遍多置一个位，可以忽略。
		/// </remarks>
		void RecordHeldEvent(const TriggerClass* pTrigger, int idx)
		{
			if (!pTrigger || idx < 0 || idx >= 32)
				return;

			if (!s_eventOrPass.Active || s_eventOrPass.pTrigger != pTrigger)
			{
				s_eventOrPass.pTrigger = pTrigger;
				s_eventOrPass.Held = 0;
				s_eventOrPass.Active = true;
			}

			s_eventOrPass.Held |= (1u << idx);
		}

		/// <summary>本遍已成立的事件掩码；没有本遍记录时返回 0。</summary>
		DWORD HeldMask(const TriggerClass* pTrigger)
		{
			if (!pTrigger || !s_eventOrPass.Active || s_eventOrPass.pTrigger != pTrigger)
				return 0;

			return s_eventOrPass.Held;
		}

		/// <summary>
		/// 按 Type->ID 找表达式（带一次缓存）。找不到返回 nullptr —— 这类触发
		/// 完全走引擎原版语义，不产生任何额外开销。
		/// </summary>
		const FS::EventLogic::Expr* FindEventLogic(const TriggerTypeClass* pType)
		{
			if (!pType || s_eventLogic.empty())
				return nullptr;

			const auto cached = s_eventLogicCache.find(pType);
			if (cached != s_eventLogicCache.end())
				return cached->second;

			const FS::EventLogic::Expr* pFound = nullptr;
			const char* pID = pType->ID;

			if (pID && *pID)
			{
				auto it = s_eventLogic.find(std::string(pID));
				if (it != s_eventLogic.end())
				{
					pFound = &it->second;
				}
				else
				{
					// 地图里写成小写或者少写前导零时，退化成不区分大小写的扫描。
					for (auto& kvp : s_eventLogic)
					{
						if (_stricmp(kvp.first.c_str(), pID) == 0)
						{
							pFound = &kvp.second;
							break;
						}
					}
				}
			}

			// 表达式引用了不存在的事件序号（删过事件、或者从别的触发抄来的式子）：
			// 当作没有表达式处理，别让一条写坏的式子把触发变成永不成立。
			if (pFound)
			{
				int eventCount = 0;
				for (const TEventClass* p = pType->FirstEvent; p; p = p->NextEvent)
					++eventCount;

				if (pFound->MaxIndex > eventCount)
				{
					FS_LOG("[FallingStars] EventLogic: 触发 %s 的表达式引用到第 %d 个事件，"
						"但这条触发只有 %d 个事件，按默认（全部成立）处理。\n",
						pID, pFound->MaxIndex, eventCount);
					pFound = nullptr;
				}
			}

			s_eventLogicCache[pType] = pFound;
			return pFound;
		}

		/// <summary>
		/// 按触发 ID 查表达式并求值。返回 false = 这条触发没有（或者写坏了）
		/// 表达式，调用方应回退到引擎默认或 @or。
		/// </summary>
		bool EvalEventLogic(const TriggerClass* pTrigger, DWORD& out)
		{
			if (!pTrigger || !pTrigger->Type)
				return false;

			// 0 条事件的触发，引擎循环不执行、标志保持 1（恒真）。别去改写它。
			if (!pTrigger->Type->FirstEvent)
				return false;

			const FS::EventLogic::Expr* pExpr = FindEventLogic(pTrigger->Type);
			if (!pExpr)
				return false;

			bool value = false;
			if (!FS::EventLogic::Eval(*pExpr, HeldMask(pTrigger), value))
				return false;

			out = value ? 1u : 0u;
			return true;
		}

		/// <summary>
		/// 出口处取改写后的返回值。返回 false = 不接管，让引擎按原版返回。
		/// 顺序：显式表达式 > @or 标记 > 引擎默认（全部成立）。
		/// </summary>
		bool PeekOrResult(const TriggerClass* pTrigger, DWORD& out)
		{
			if (!pTrigger || !s_eventOrPass.Active || s_eventOrPass.pTrigger != pTrigger)
				return false;

			if (!IsEventOrType(pTrigger->Type))
				return false;

			// 0 条事件的触发，原版循环不执行、标志保持 1（恒真）。这里同样交回原版。
			if (!pTrigger->Type->FirstEvent)
				return false;

			out = s_eventOrPass.Held ? 1u : 0u;
			return true;
		}

		/// <summary>出口处的统一入口：表达式优先，其次 @or，都不是就不接管。</summary>
		bool ResolveEventResult(const TriggerClass* pTrigger, DWORD& out)
		{
			if (EvalEventLogic(pTrigger, out))
				return true;

			return PeekOrResult(pTrigger, out);
		}

		void ClearEventOrPass()
		{
			s_eventOrPass.pTrigger = nullptr;
			s_eventOrPass.Held = 0;
			s_eventOrPass.Active = false;
		}

		/// <summary>
		/// 从地图 INI 读事件表达式。段名 [FallingStarsEventLogic]，键 = 触发的
		/// 8 位 ID（与 [Triggers] / [Events] 的键完全相同，也是 Type->ID），
		/// 值 = 表达式。在 TriggerTypeClass::LoadFromINIList 的入口调用，此时
		/// 类型还没建立，所以只解析成 RPN 存起来，等求值时再按 ID 去对。
		/// </summary>
		void LoadEventLogic(CCINIClass* pINI)
		{
			s_eventLogic.clear();
			s_eventLogicCache.clear();

			if (!pINI || !Enabled)
				return;

			static const char* kSection = "FallingStarsEventLogic";

			const int count = pINI->GetKeyCount(kSection);
			for (int i = 0; i < count; ++i)
			{
				const char* pKey = pINI->GetKeyName(kSection, i);
				if (!pKey || !*pKey)
					continue;

				char buffer[256] { 0 };
				if (pINI->GetString(kSection, pKey, buffer, sizeof(buffer)) <= 0 || !buffer[0])
					continue;

				FS::EventLogic::Expr expr;
				if (!FS::EventLogic::Parse(buffer, expr))
				{
					FS_LOG("[FallingStars] EventLogic: 触发 %s 的表达式 \"%s\" 语法错误，"
						"该触发回退到引擎默认（全部成立）。\n", pKey, buffer);
					continue;
				}

				FS_LOG("[FallingStars] EventLogic: 触发 %s <- \"%s\"（引用到第 %d 个事件）\n",
					pKey, buffer, expr.MaxIndex);

				s_eventLogic[std::string(pKey)] = std::move(expr);
			}
		}

		/// <summary>
		/// 换图时清掉按指针记的东西，避免地址复用造成误判。
		/// </summary>
		/// <remarks>
		/// 只清指针相关的两处（@or 集合、类型->表达式缓存）。表达式本体按
		/// ID 字符串存，故意留着：读档（.sav）走 0x683613，不经过地图 INI，
		/// 这里清掉的话同一局存档再读回来表达式就没了。真正换图时
		/// LoadEventLogic 会先整体清空再重读，所以不会串图。
		/// </remarks>
		void ForgetEventOr()
		{
			s_eventOr.clear();
			s_eventLogicCache.clear();
			ClearEventOrPass();
		}

	} // namespace MultiTrigger
} // namespace FS

// ---------------------------------------------------------------------------
// Hook A：TagTypeClass::Read_INI 里取触发字段的位置
//
//   0x6E6126  push 817F70h          ; ","
//   0x6E612B  push 0
//   0x6E612D  call 7C9CC2           ; strtok(NULL, ",")  -> 触发名（第 3 个 token）
//   0x6E6132  add  esp,8
//   0x6E6135  mov  ecx,eax
//   0x6E6137  call 727AA0           ; ★ 本 hook 覆盖这 5 字节
//   0x6E613C  pop  edi
//   0x6E613D  mov  [ebp+0A0h],eax   ; FirstTrigger = 结果
//
// 进去时 ECX = 触发名，EBP = TagTypeClass*。返回 0x6E613C 让引擎自己执行
// pop edi → mov [ebp+0A0h],eax，EAX 由我们先写好。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x6E6137, MultiTrigger_TagType_ReadINI, 0x5)
{
	GET(TagTypeClass*, pType, EBP);
	GET(char*, pToken, ECX);

	TriggerTypeClass* pFirst = pToken ? FS::MultiTrigger::GetTriggerType(pToken) : nullptr;

	if (FS::MultiTrigger::Enabled && pToken)
	{
		std::vector<TriggerTypeClass*> extra;
		bool eventOr = false;
		bool modeSet = false;

		for (int guard = 0; guard < FS::MultiTrigger::kMaxTriggersPerTag; ++guard)
		{
			char* pNext = FS::MultiTrigger::StrTok(nullptr, ",");
			if (!pNext)
				break;

			// strtok 只按 ',' 切，空格要自己剥；尾部空格必须就地截断，
			// 否则 GetInstanceByName 会因为 strcmp 不等而 new 出一个垃圾类型。
			while (*pNext == ' ' || *pNext == '\t')
				++pNext;
			if (!*pNext)
				continue;

			char* pEnd = pNext + std::strlen(pNext);
			while (pEnd > pNext && (pEnd[-1] == ' ' || pEnd[-1] == '\t'))
				*--pEnd = '\0';
			if (!*pNext)
				continue;

			// "@or" / "@all"：事件级 OR 的声明。绝不能拿它去 GetTriggerType ——
			// GetInstanceByName 查不到名字就会 new 一个叫 "@or" 的空触发类型。
			if (*pNext == '@')
			{
				eventOr = (::_stricmp(pNext, "@or") == 0);
				modeSet = true;
				continue;
			}

			TriggerTypeClass* pTT = FS::MultiTrigger::GetTriggerType(pNext);
			if (pTT && pTT != pFirst)
				extra.push_back(pTT);
		}

		// 只有行里真的写了 @or / @all 才改声明：没写的标签行不去擦掉别的
		// 标签已经立好的标记（同一个触发名可能被多条 [Tags] 行引用）。
		if (modeSet)
		{
			FS::MultiTrigger::MarkEventOrType(pFirst, eventOr);

			for (TriggerTypeClass* pTT : extra)
				FS::MultiTrigger::MarkEventOrType(pTT, eventOr);

			FS_LOG("[FallingStars] MultiTrigger: 标签 \"%s\"(%s) 事件级模式=%s\n",
				pType->Name, pType->ID, eventOr ? "OR(任一成立)" : "AND(原版)");
		}

		FS::MultiTrigger::NoteExtra(pType, std::move(extra));
	}
	else
	{
		// 关掉时完全走原版：只取第一个 token，附加表保持干净。
		FS::MultiTrigger::NoteExtra(pType, {});
	}

	R->EAX(reinterpret_cast<DWORD>(pFirst));
	return 0x6E613C;
}

// ---------------------------------------------------------------------------
// Hook B：TagClass 构造函数尾部
//
//   0x6E4F54  8B C6        mov eax,esi              (2)
//   0x6E4F56  5F 5E 5B     pop edi / pop esi / pop ebx (3)
//   0x6E4F59  C2 04 00     retn 4                   → 函数 sub_6E4DE0 到此结束
//
// ★ size 必须为 5，不能写 2。
//   Syringe 往 hook 点写入的是一条 5 字节的 `jmp rel32`，备份的字节数由
//   此处 size 决定。若写 2，则 pop edi/pop esi/pop ebx 三个出栈会被 jmp
//   的位移字节覆盖、却不进备份：返回时 ESP 错位 + 跳回点落在指令中间。
//   实测后果即 TagClass 构造返回后调用野指针（崩溃 EIP=0x3EFC8680，
//   EBP=0x40，Access=0xBF）。
//   mov eax,esi + 三个 pop 恰好 5 字节，0x6E4F59 的 retn 4 是干净边界，
//   所以 5 是唯一正确值。
//
// ESI = this（TagClass*）。返回 0 让 Syringe 执行被偷的这 5 字节后，
// 直落 0x6E4F59 的 retn 4 正常返回。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x6E4F54, MultiTrigger_TagCtor_AppendTriggers, 0x5)
{
	GET(TagClass*, pThis, ESI);
	FS::MultiTrigger::AppendExtraTriggers(pThis);
	return 0;
}

// ---------------------------------------------------------------------------
// Hook C：RaiseEvent 收尾 —— 跳过 SetTag(0)（把标签从单位身上摘掉）
//
//   sub_6E53A0（TagClass::RaiseEvent）在触发链跑完后：
//
//   0x6E548F  mov al,[esp+14h+var_2]     ; 有触发"消费掉了这个标签"吗
//   0x6E5493  mov byte ptr [ebp+35h],0   ; IsExecuting = false
//   0x6E5497  test al,al
//   0x6E5499  jz  short loc_6E54E1
//   0x6E549B  test edi,edi               ; edi = 标签持有者(ObjectClass*)
//   0x6E549D  jz  short loc_6E54AD
//   0x6E549F  cmp [edi+34h],ebp  ← ★ 本 hook 覆盖这 5 字节（3+2）
//   0x6E54A2  jnz short loc_6E54AD
//   0x6E54A4  push 0
//   0x6E54A6  mov ecx,edi
//   0x6E54A8  call sub_5F5B50            ; ObjectClass::SetTag(nullptr)
//
// var_2 只在 Volatile(0) 命中、或 SemiPersistant(1) 且标签被多个单位占用时
// 被置 1。多触发标签一旦在这里被摘掉，单位身上就没有标签了，剩下几条触发
// 永远不会再被 RaisedEvent 轮到 —— 所以直接跳到 loc_6E54AD（随后的
// "标签被触发"音效块），保留 SetTag。
//
// EBP = TagClass*，EDI = 持有者。返回 0 时 Syringe 要在跳板里重放被偷的
// 5 字节，其中 jnz 是相对跳转 —— 老版本 Syringe 没有 ReladdrInstructionFixup，
// 重放会跳到错误地址。所以这里不返回 0，而是把原版语义直接写出来：
//   · 条件成立（标签就挂在这个单位上）→ 0x6E54A4（push 0 / SetTag(0)）
//   · 否则                          → 0x6E54AD（跳过 SetTag，去音效块）
// 两条路都不再重放任何相对跳转指令。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x6E549F, MultiTrigger_KeepTag_SkipSetTag, 0x5)
{
	GET(TagClass*, pTag, EBP);
	GET(ObjectClass*, pOwner, EDI);

	if (FS::MultiTrigger::ShouldKeepTagAlive(pTag))
		return 0x6E54AD; // 保留标签：不摘

	if (!pOwner || pOwner->AttachedTag != pTag)
		return 0x6E54AD; // 原版 jnz 分支

	return 0x6E54A4;     // 原版顺序：SetTag(0)
}

// ---------------------------------------------------------------------------
// Hook D：RaiseEvent 收尾 —— 跳过 TagClass 的销毁
//
//   0x6E54E1  mov al,[esp+14h+var_1]
//   0x6E54E5  pop edi
//   0x6E54E6  test al,al
//   0x6E54E8  pop esi
//   0x6E54E9  jz  short loc_6E5549       ; var_1 == 0 → 不销毁
//   0x6E54EB  mov dl,1
//   0x6E54ED  mov ecx,ebp        ← ★ 本 hook 覆盖这 7 字节
//   0x6E54EF  call sub_7258D0            ; AbstractClass 删除（TagClass）
//   0x6E54F4  ...                        ; 删除后的收尾（清全局引用等）
//
// var_1 在 Volatile(0) 命中、或 SemiPersistant(1) 且只有一个持有者时被置 1。
// 删除标签等于把其余触发一起丢掉，所以直接跳到函数尾声 loc_6E5549：
//
//   loc_6E5549  mov al,bl / pop ebp / pop ebx / pop ecx / retn 14h
//
// 跳转点 EDI/ESI 已经由 0x6E54E5 / 0x6E54E8 恢复，栈只差 epilogue 的三次
// pop + retn 14h，所以这是唯一安全的落点（不能落到 0x6E54F4，那段是
// "刚删完对象"的收尾逻辑，会往全局表里塞已失效指针）。
//
// 放行时同理不返回 0（被偷的 7 字节里含相对 call，老 Syringe 无法重放），
// 而是自己按原版参数调一次 0x7258D0 再落到 0x6E54F4：
//   ecx = TagClass*，dl = 1 → 用 __fastcall（ECX/EDX）原样对上。
// 0x7258D0 以 retn 结尾（无栈参数），所以这样调栈是平的。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x6E54ED, MultiTrigger_KeepTag_SkipDestroy, 0x7)
{
	GET(TagClass*, pTag, EBP);

	if (FS::MultiTrigger::ShouldKeepTagAlive(pTag))
	{
		FS_LOG("[FallingStars] MultiTrigger: 标签 \"%s\"(%s) 保活（Persistence=%d），"
			"跳过销毁，其余触发继续有效\n",
			pTag->Type ? pTag->Type->Name : "?",
			pTag->Type ? pTag->Type->ID : "?",
			pTag->Type ? static_cast<int>(pTag->Type->Persistence) : -1);

		return 0x6E5549; // 直接进尾声，返回 bl（是否有触发执行过）
	}

	using RemoveFn = void (__fastcall*)(TagClass*, int);
	reinterpret_cast<RemoveFn>(0x7258D0)(pTag, 1);

	return 0x6E54F4;
}

// ---------------------------------------------------------------------------
// Hook E：事件级 OR —— 记录"这一遍有哪些事件成立"
//
//   sub_7264C0（TriggerClass::RegisterEvent）遍历事件链，每命中一条都进同一段：
//
//   0x72654F  8B CF              mov  ecx,edi        (2)  ← 分支目标，不能挂这里：
//   0x726551  E8 DA 94 FF FF     call 0x71FA30       (5)     紧跟 5 字节 call，
//                                                              且 return 0 要在跳板里
//                                                              重放带 rel32 的 call
//   0x726556  85 C0              test eax,eax
//   0x726558  74 0A              je   0x726564
//   0x72655A  8B CF / E8 CF..    mov ecx,edi / call 0x71FA30
//   0x726561  89 46 2C           mov  [esi+0x2C],eax
//   0x726564  8A 44 24 24        mov  al,[esp+0x24]   (4)  ← ★ Hook E
//   0x726568  84 C0              test al,al          (2)
//
// 选 0x726564 的理由：两条分支（0x726558 的 je 与 0x726561 之后的直落）都经过它，
// "事件已被位图记住"的那条路（0x72650F jne 0x72654F）同样走到这里，所以它覆盖
// 全部"成立"情形；且这几条都是纯寄存器/栈操作，没有相对跳转。
//
// size 必须写 6：Syringe 写进来的是 5 字节 jmp，若写 4，0x726568 的 test 首字节
// 会被 jmp 位移吃掉却不进备份。6 = mov(4) + test(2)，边界 0x72656A 干净。
//
// ESI = TriggerClass*，EBX = 事件序号（0 起）。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x726564, EventOR_RecordHeld, 6)
{
	GET(const TriggerClass*, pTrigger, ESI);
	GET(int, idx, EBX);

	FS::MultiTrigger::RecordHeldEvent(pTrigger, idx);
	return 0;
}

// ---------------------------------------------------------------------------
// Hook F：事件级 OR —— 改写判定结果
//
// 引擎把"全部成立"存在一个字节里（入口 ESP-1，即 entry 处 `push ecx` 那个
// 临时槽的最高字节），全函数只有三处碰它：
//
//   0x7264E2  C6 44 24 0F 01   mov byte [esp+0x0F],1   ; 初始 true（此时 4 个 push）
//   0x726549  88 44 24 13      mov [esp+0x13],al       ; 某条判假 → 清 0（此时 5 个 push）
//   0x726591  8A 44 24 13      mov al,[esp+0x13]       ; ← ★ Hook F（读）
//
// （0x0F 与 0x13 指向同一字节：一个是 4 个寄存器入栈时的偏移，一个是 5 个时的。）
//
// 所以只要在这一处把字节改掉，后面 0x726596 的 test al,al（决定是否调 0x726400
// ResetTimers）与 0x7265A9 的 mov al,[esp+0xF]（真正的返回值）读到的就都是
// 我们写的值 —— 不需要再挂第二个出口。
//
// size = 5：0x726591 的 mov(4) + 0x726595 的 pop ebp(1)，边界 0x726596 干净。
// return 0 让 Syringe 重放这两条（都是栈相对，重放安全），pop ebp 由它自己完成。
//
// Stack8 的偏移基准是 hook 点当时的 ESP，与引擎指令里的 [esp+0x13] 完全一致。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x726591, EventOR_FlagAfterLoop, 5)
{
	GET(const TriggerClass*, pTrigger, ESI);

	DWORD result = 0;

	// 显式表达式（FA2 里填的 "1 and 2 or 3"）优先，其次才是标签行尾的 @or。
	const bool taken = FS::MultiTrigger::ResolveEventResult(pTrigger, result);

	// 一次遍历到此结束，状态只在这一遍内有效。
	FS::MultiTrigger::ClearEventOrPass();

	if (taken)
		R->Stack8(0x13, static_cast<BYTE>(result));

	return 0;
}

// ---------------------------------------------------------------------------
// 模块自注册
// ---------------------------------------------------------------------------
class MultiTriggerModule final : public FS::IModule
{
public:
	static MultiTriggerModule& Instance()
	{
		static MultiTriggerModule instance;
		return instance;
	}

	const char* Name() const override { return "MultiTrigger"; }

	void OnLoad() override
	{
		FS::MultiTrigger::LoadConfig();
		FS_LOG("[FallingStars] MultiTrigger module ready (一个标签多条触发 + 事件级 @or / 表达式).\n");
	}

	// 事件表达式来自地图 [FallingStarsEventLogic] 段，每局读一次。
	void OnScenarioLoad(CCINIClass* pINI) override
	{
		FS::MultiTrigger::LoadEventLogic(pINI);
	}

	// 换图时必须清掉按指针记的集合：TriggerTypeClass 随场景销毁，新场景可能
	// 复用同一地址，残留项会让某条触发被误判成 @or。
	void OnScenarioClear() override
	{
		FS::MultiTrigger::ForgetEventOr();
	}
};

REGISTER_MODULE(MultiTriggerModule)
