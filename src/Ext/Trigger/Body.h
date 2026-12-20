#pragma once

class TagClass;

// ---------------------------------------------------------------------------
// MultiTrigger —— 让【同一个标签】直接挂多条触发
//
// 原版地图格式 [Tags] 每行只有三段：
//     ID=Persistence,Name,Trigger
// 第三个 token 就是触发名，引擎只取这一个，剩下的全部被 strtok 丢掉。
// 所以"一个标签只能有一个触发"是【地图行格式】的限制，不是引擎能力的限制 ——
// TagTypeClass +0xA0 是一个 TriggerTypeClass 链表，本来就能挂 N 条。
//
// 本模块做两件事：
//   1) hook TagTypeClass::Read_INI 取触发字段的位置（0x6E6137），把该行后面
//      所有 token 也一并解析，记到 DLL 侧的附加表里；
//   2) hook TagClass 构造函数尾部（0x6E4F54），把这些附加触发实例化成
//      TriggerClass 并接到实例链尾。
//
// 于是地图里写：
//     0A000001=2,Boss,A,B,C
// 这个标签就同时拥有 A、B、C 三条触发，语义上就是"一个标签多个触发"。
// 单位身上仍然只绑 Boss 这一个标签，什么都不用额外配。
//
// 配置（游戏根目录 FallingStars.ini，可缺省）：
//     [MultiTrigger]
//     Enable=yes
//
// ---------------------------------------------------------------------------
// 持久性怎么处理（2026-11-29 重做）
//
// 引擎的持久性是【标签级】的：Volatile(0) 命中一条就把整个标签从单位上摘掉
// 并删除（0x6E549F 的 SetTag(0) + 0x6E54ED 的删除），多触发下等于只活第一条。
// 早先的做法是把标签强制改成 Persistent(2)，代价是"永不摘除"，而 Persistent
// 分支【不会】禁用命中的那条触发（RaiseEvent 只调 FireActions），于是像"任何
// 事件(8)"这种持续为真的条件会每帧重放 → 无限触发。
//
// 现在的做法不做任何改写，只拦掉"摘标签/删标签"两步：
//   · 持久性保持地图里写的原值 → 引擎照原样在 FireActions 之后调 0x726720
//     把【命中的那一条】TriggerClass 置为禁用（+0x30=1）；
//   · 跳过 SetTag(0)（0x6E549F）和 TagClass 删除（0x6E54ED），标签与其余
//     触发全部存活，后面几条仍有机会命中。
// 净效果：每条触发各执行一次、各自自我禁用，标签留在单位上。持久性是 2 的
// 标签完全不受影响（原版就是每帧执行）。
// ---------------------------------------------------------------------------

namespace FS
{
	namespace MultiTrigger
	{
		/// <summary>总开关。关掉后 hook 仍在，但完全走原版行为（只取第一个触发）。</summary>
		extern bool Enabled;

		/// <summary>读 FallingStars.ini（[MultiTrigger] / [MultiTag] 都认）。可重复调用，只生效一次。</summary>
		void LoadConfig();

		/// <summary>把当前配置写进日志。</summary>
		void DumpConfig();

		/// <summary>
		/// 该标签是否是"多触发标签"（Type 在附加表里且至少有一条附加触发）。
		/// </summary>
		bool IsMultiTriggerTag(const TagClass* pTag);

		/// <summary>
		/// RaiseEvent 收尾时是否要保住这个标签（跳过 SetTag(0) 与删除）。
		/// 条件：多触发标签 + 持久性不是 Persistent(2)。
		/// </summary>
		bool ShouldKeepTagAlive(const TagClass* pTag);
	}
}
