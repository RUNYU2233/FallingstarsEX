#pragma once

#include <YRpp.h>

// ===========================================================================
// CinematicBars（电影黑幕）—— 触发结果 530
//
//   在【指挥区】（战术视图 ViewBounds，不含侧边栏与顶部命令栏）上下各绘制
//   一条纯黑遮盖，模拟命令与征服：将军剧情过场的"电影式黑幕"（letterbox）。
//
//   ★ 出现 / 停留 / 消失 三段式（电影式淡入淡出）：
//       1) 滑入：黑幕从上下边缘缓慢展开到目标高度（时长 = BackGroundDropTime）
//       2) 停留：保持满高度（时长 = P1 参数）
//       3) 滑出：缓慢收回边缘消失（时长 = BackGroundDropTime）
//     全部使用 smoothstep 缓动，不会突然弹出/闪断。
//
//   黑幕高度由 rules 的 [General] BackGroundWidth 定义（单边占指挥区高度的
//   百分比，整数；未定义时默认 10 → 上下各占 10%）。
//
//   动作号 530 的选定：FA2 数据中 500-567 为 Phobos/Ares 等扩展密集段，
//   800+ 另有占用；568-599 空闲 → 取 530，不与现有扩展冲突。
//
//   参数（FA2）：
//     ★ 地编把【停留时间（帧）】填在触发动作的第一个数值栏（= 动作行 P1 / token2）。
//       关键陷阱：引擎 TActionClass::LoadFromINI（0x6DD5B0）把 P1 当【模式位】
//       （`cmp ebx,0xb` 选解析分支）解析，从不把它当作数据写入任何字段 →
//       数值被丢弃，永远走默认时长。已反汇编 0x6DD602 证实：mode 0 写 [ebp+0x90]、
//       mode 4 写 Text，P1 仅作 switch 索引、不落库。
//       故 FallingStars 在 LoadFromINI 的 Hook 11（0x6DD602，此时 EBX 正好 =
//       atoi(P1)）直接把该数值【写入 TActionClass::Value2 字段】
//       （偏移 0x44；反汇编确认 LoadFromINI 整个函数对 0x44/0x48 均无写入，
//        对自定义动作 530 是死字段，可安全劫持），HandleAction 直接读
//        pAction->Value2
//       作停留帧数。此机制不依赖指针身份 / FAData 模式位，彻底规避「捕获表键
//       不匹配 / ClearAll 清空」导致的回退默认问题（修复「地编输入被无视、
//       永远默认时长」）。
//     P1 数值 = 停留时间（帧，60 帧 = 1 秒）：
//               值 0 或未填 → 默认 DefaultHoldFrames（240 帧 = 4 秒）
//               >0          → 停留 N 帧
//               <0          → 不停留（滑入后立即滑出）
//       总存在时间 = 滑入(BackGroundDropTime) + 停留(P1) + 滑出(BackGroundDropTime)。
//       重复触发 → 重新展开并重新计时。
// ===========================================================================

namespace FS
{
	namespace CinematicBars
	{
		/// <summary>触发结果编号：530（电影黑幕）。</summary>
		static constexpr int Action_CinematicBars = 530;

		/// <summary>rules 键：[General] BackGroundWidth（单边高度百分比，默认 20）。</summary>
		static constexpr int DefaultBarPercent = 10;
		/// <summary>安全上限：单边最多 45%，避免遮住整个指挥区导致不可玩。</summary>
		static constexpr int MaxBarPercent = 45;

		/// <summary>参数未指定时的默认停留时间（帧）：240 = 4 秒。</summary>
		static constexpr int DefaultHoldFrames = 240;

		/// <summary>rules 键：[General] BackGroundDropTime（滑入/滑出时间，帧，默认 60 = 1 秒）。</summary>
		static constexpr int DefaultFadeFrames = 60;
		/// <summary>滑入/滑出时间的上下限（帧）：1 ~ 600（约 0.017 ~ 10 秒）。</summary>
		static constexpr int MinFadeFrames = 1;
		static constexpr int MaxFadeFrames = 600;

		/// <summary>处理动作 530（启动黑幕并计时）。</summary>
		void HandleAction(TActionClass* pAction);

		/// <summary>每帧绘制（由共享渲染点 GScreenClass::Render 调用）。</summary>
		void RenderAll();

		/// <summary>场景重载/清空时立即关闭黑幕。</summary>
		void ClearAll();

		/// <summary>当前是否启用（供调试与模块自测）。</summary>
		bool IsEnabled();
	}
}
