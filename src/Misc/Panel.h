#pragma once

// ⚠️ 引入本头文件前必须先 #include <windows.h> 并 #undef DrawText：
// 否则 YRpp 的 Surface::DrawText 成员声明会被 windows.h 的宏改写成
// DrawTextW，导致 DSurface::Composite->DrawText(...) 报 C2665
// （与 ColoredSubtitle / UnitCounter / CinematicBars 完全同因）。

#include <YRpp.h>

// ===========================================================================
// Panel —— 游戏内常驻开关按钮 + 小面板（画在 DSurface::Composite 上）
//
// 需求（2026-09-24 用户确认）：
//   1) 屏幕上常驻一个【开关按钮】，点它切换面板显隐（再点一次关闭）
//   2) 面板大小 = 指挥区（DSurface::ViewBounds）的【一半】，居中于指挥区
//   3) 面板内两个按钮：按钮一 → 界面一、按钮二 → 界面二
//   4) 面板右上角另有【关闭按钮】
//
// ★ 为什么画在 Composite 而不是 Win32 对话框：
//   简报对话框那套（DlgProc / WM_CTLCOLOR* 黑画刷 / 创建时机）坑太多；
//   这里直接在游戏的合成表面上自绘，与 ColoredSubtitle（中心字幕 526）
//   完全同机制（FillRect / FillRectTrans / DrawText），可控且无需子窗口。
//
// ★ 颜色陷阱（来自 ColoredSubtitle 实测）：
//   YR 的 DrawText / FillRect 的 COLORREF 是固定 16 位 RGB565
//   （YRpp COLOR_RED=0xF800、COLOR_WHITE=0xFFFF 佐证），
//   不能直接用 Windows RGB()（32 位 0x00BBGGRR，红蓝互换），必须手动转换。
// ===========================================================================

namespace FS
{
	namespace Panel
	{
		/// <summary>触发结果 531：解锁固定页面（数值栏 = 页面 idx；在引用它的所有面板生效）。</summary>
		static constexpr int Action_UnlockPage = 531;

		// ===================================================================
		// ★ 面板总开关（写在 rules 的 [FallingStars] 段）
		//     PanelEnabled=no ⇒ 本功能完全关闭：不注册页面、不注入演示页、
		//     不绘制（含常驻开关按钮）、不响应 531/532/533/534、不弹解锁提示。
		//     默认 yes（不写即启用）。地图 INI 优先于 MISSIONMD.INI。
		// ===================================================================
		static constexpr const char* PanelSection = "FallingStars";
		static constexpr const char* PanelEnabledKey = "PanelEnabled";

		/// <summary>面板功能是否启用（总开关；关闭时本模块整体停用）。</summary>
		bool IsEnabled();
		/// <summary>触发结果 532：消除 / 锁定固定页面（数值栏 = 页面 idx；使其重新隐藏）。</summary>
		static constexpr int Action_RemovePage = 532;

		/// <summary>触发结果 533：接取 / 取消接取任务。
		///   数值栏1（P1）= 页面 idx（全局注册序号，与 531/532 同一套）；
		///   数值栏2（P2）= 1 接取（未接取 → 进行中）/ 2 取消接取（回到未接取）。
		///   ★ 仅 IsMission=yes 的页面有效。只有"已接取（进行中）"的任务，
		///     才能被触发结果 534 结算（完成 / 失败）。</summary>
		static constexpr int Action_AcceptMission = 533;

		/// <summary>触发结果 534：任务结算（完成 / 失败）。
		///   数值栏1（P1）= 完成文本选择：1=CompleteStandardEasy / 2=CompleteStandardNormal /
		///                 3=CompleteStandardHard / 4=CompleteFailed；
		///   数值栏2（P2）= 最终状态：1=成功（状态行绿字）/ 2=失败（状态行红字）。
		///   ★ 只对【已接取（进行中）】的任务页面生效；未接取 / 已结算的页面不受影响。</summary>
		static constexpr int Action_CompleteMission = 534;

		/// <summary>
		/// 自定义动作处理器（531 解锁 / 532 消除 / 533 接取 / 534 结算）。
		/// 由 UnitCounter.cpp 的 Hook 1（0x7265C0 FireActions）转交；
		/// 参数解析：P1 已被 LoadFromINI 钩子捕获进 Value2，P2 在 Value。
		/// </summary>
		void HandleAction(int actionId, TActionClass* pAction, TriggerClass* pTrigger);

		/// <summary>每帧绘制与鼠标命中检测（由共享渲染点 0x4F4583 调用）。</summary>
		void RenderAll();

		/// <summary>判断当前鼠标是否落在面板区域 / 常驻开关按钮上（供点击拦截 hook 调用）。</summary>
		bool ShouldEatClick();

		/// <summary>
		/// 从地图 INI 读取页面系统（Phobos 风格：由 hook 传入 CCINIClass*）。
		///   [PageTypes]        0=小节名,1=... 注册页面
		///   每个小节          UIName= / Page.CSF= 填 CSF 键名
		///   [MissionPages]    1=,2=,3= 指定任务面板引用的页面
		///   [InformationPages]1=,2=,3= 指定信息面板引用的页面
		/// </summary>
		void LoadFromINI(CCINIClass* pINI);

		/// <summary>解锁指定面板的固定页面：panelId=1 任务面板 / 2 信息面板；index=全局页面 idx。首次解锁播提示音 + 弹 toast。</summary>
		void UnlockPage(int panelId, int index);
		/// <summary>消除 / 锁定指定面板的固定页面：panelId=1 任务面板 / 2 信息面板；index=全局页面 idx，并取消其选中。</summary>
		void RemovePage(int panelId, int index);

		/// <summary>接取（accept=true）/ 取消接取（accept=false）任务页面（触发结果 533）。
		/// index=全局页面 idx；仅 IsMission=yes 的页面有效。接取后状态为"进行中"。</summary>
		void AcceptMission(int index, bool accept);

		/// <summary>任务结算（触发结果 534）：把【所有已接取（进行中）】的任务页面标记为完成 / 失败。
		/// textSel=1..4 选择 CompleteStandardEasy / Normal / Hard / Failed 的文本；
		/// success=true 状态行绿字"任务完成"，false 红字"任务失败"。</summary>
		void CompleteMission(int textSel, bool success);

		/// <summary>场景切换时清空页面数据。</summary>
		void ClearAll();
	}
}
