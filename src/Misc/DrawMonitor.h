#pragma once

// ===========================================================================
// DrawMonitor —— 通用绘制行为监控（诊断用）
//
// 用途：判断某个界面/状态下，游戏是否还在走渲染链路。
//   看心跳日志的【增量】：render/blit 增量为 0 ⇒ 游戏渲染已停止；
//   仍在增长 ⇒ 游戏仍在渲染。
//
// 2026-09-24 清理：随 BriefingButtons 一并移除简报对话框专用监控
//   （原 0x65F520 简报入口钩点、DlgProc 消息直方图）。现只保留通用帧/渲染统计。
//
// 钩点（均反汇编确认落在完整指令边界，且不与现有 hook 冲突）：
//   0x623120 size 5 = call 0x5d4d50                     → 全局帧函数（每帧）
//   0x4F4780 size 7 = sub esp,0x5c; mov eax,[esp+0x60]  → DoBlit（每次呈现）
//   Render（0x4F4583）已被 UnitCounter 占用 ⇒ 由 UnitCounter 钩点转发 NoteRender()
// ===========================================================================

namespace FS
{
	namespace DrawMonitor
	{
		/// <summary>全局帧函数每帧调用一次。</summary>
		void NoteFrame();

		/// <summary>GScreenClass::Render 每帧渲染一次（由 UnitCounter 钩点转发）。</summary>
		void NoteRender();

		/// <summary>DoBlit 每次把后台缓冲呈现到屏幕时调用。</summary>
		void NoteBlit();
	}
}
