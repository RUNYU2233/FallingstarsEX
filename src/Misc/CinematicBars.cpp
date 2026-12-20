// 必须在引入 YRpp 头之前取消 windows.h 的 DrawText 宏：
// 否则 Surface::DrawText 的成员声明会被预处理器改写成 DrawTextW
// （与 UnitCounter / ColoredSubtitle 同因）。
#include <windows.h>
#undef DrawText

#include "CinematicBars.h"

#include <Core/Logging.h>
#include <Core/DrawHelpers.h> // FS::Draw::SmoothStep
#include <Core/Module.h>
// DSurface / CCINIClass / Drawing（COLOR_BLACK）等均由 CinematicBars.h 的 <YRpp.h> 提供

// ===========================================================================
// CinematicBars（电影黑幕）实现
//
// 渲染时机：与 UnitCounter / ColoredSubtitle 共用同一个渲染点
//   （GScreenClass::Render 内 0x4F4583：UI 之上、鼠标之下），
//   且排在最前面调用 —— 计数器与彩色字幕绘制在黑幕【之上】，不被遮盖。
//
// 计时：RenderAll 每帧被调用一次（引擎每帧渲染一次），直接按帧推进计数。
// ===========================================================================

namespace FS
{
	namespace CinematicBars
	{
		bool s_active = false;   // 是否处于显示周期
		int s_elapsed = 0;       // 已存在帧数（从触发算起）
		int s_hold = 0;          // 本次停留帧数（P1）
		int s_total = 0;         // 本次总帧数 = 滑入 + 停留 + 滑出

		// 停留帧数不另设捕获表：在 LoadFromINI 的 Hook 11（0x6DD602，EBX=atoi(P1)
		// 瞬间）直接写入 TActionClass::Value2（偏移 0x44）。反汇编确认 LoadFromINI
		// 整个函数对 0x44/0x48 均无写入，对自定义动作 530 是死字段，可安全劫持；
		// HandleAction 直接读 pAction->Value2，无需指针身份匹配，彻底规避「map 键
		// 不匹配 / ClearAll 清空表」导致的回退默认问题。

		// -------------------------------------------------------------------
		// 黑幕单边高度百分比：读 rules（INI_RA2MD = rulesmd.ini）的
		//   [General] BackGroundWidth，整数百分比（20 = 20%）。
		//   未定义 → 默认 20；越界 clamp 到 [0, MaxBarPercent]。
		//   只读一次并缓存（INI 内容运行期不变，避免每帧解析开销）。
		// -------------------------------------------------------------------
		static int GetBarPercent()
		{
			static const int s_percent = []() -> int
			{
				const int raw = CCINIClass::INI_RA2MD.ReadInteger(
					"General", "BackGroundWidth", DefaultBarPercent);
				if (raw < 0)
					return 0;
				if (raw > MaxBarPercent)
					return MaxBarPercent;
				return raw;
			}();
			return s_percent;
		}

		// -------------------------------------------------------------------
		// 滑入 / 滑出动画时长（帧）：读 rules 的
		//   [General] BackGroundDropTime（默认 60 = 1 秒），clamp 到
		//   [MinFadeFrames, MaxFadeFrames]；与百分比同样只解析一次并缓存。
		//   注：展开与收回各占该时长，均包含在 P3 指定的存在时间内。
		// -------------------------------------------------------------------
		static int GetFadeFrames()
		{
			static const int s_frames = []() -> int
			{
				const int raw = CCINIClass::INI_RA2MD.ReadInteger(
					"General", "BackGroundDropTime", DefaultFadeFrames);
				if (raw < MinFadeFrames)
					return MinFadeFrames;
				if (raw > MaxFadeFrames)
					return MaxFadeFrames;
				return raw;
			}();
			return s_frames;
		}

		// 缓动：smoothstep —— 展开/收回更平滑（首尾慢、中间快）
		// 实现已收进公共库 Core/DrawHelpers.h（原为三个模块各一份副本）。
		using FS::Draw::SmoothStep;

		bool IsEnabled()
		{
			return s_active;
		}

		void HandleAction(TActionClass* pAction)
		{
			if (!pAction)
				return;

		// 取 LoadFromINI 时写入 TActionClass::Value2 的 P1（地编第一栏数值，
		// EBX=atoi(P1) 处直接写入，引擎不会改写该字段）。
		//   值 0/未填 → 默认 4 秒；>0 → 停留该帧数；<0 → 不停留（滑入后立即滑出）
		int hold = pAction->Value2;
		if (hold == 0)
			hold = DefaultHoldFrames;
		else if (hold < 0)
			hold = 0;

			// 总时长 = 滑入 + 停留 + 滑出（滑入/滑出时长 = [General] BackGroundDropTime）
			const int fade = GetFadeFrames();
			s_hold = hold;
			s_total = hold + fade * 2;
			s_elapsed = 0;
			s_active = true;

			FS_LOG("[FallingStars] CinematicBars: 启动黑幕 滑入/滑出=%d 帧 停留=%d 帧 总计=%d 帧(约%.1f秒) 单边=%d%%\n",
				fade, hold, s_total, s_total / 60.0, GetBarPercent());
		}

		void RenderAll()
		{
			if (!s_active)
				return;

			// 帧推进（每帧一次）
			++s_elapsed;
			if (s_elapsed > s_total)
			{
				s_active = false; // 时间到 → 自动消失
				FS_LOG("[FallingStars] CinematicBars: 时间到，黑幕消失\n");
				return;
			}

			const int percent = GetBarPercent();
			if (percent <= 0)
				return;

			DSurface* pSurface = DSurface::Composite;
			if (!pSurface)
				return;

			// 指挥区 = 战术视图（不含侧边栏与顶部命令栏）
			const RectangleStruct& bounds = DSurface::ViewBounds;
			if (bounds.Width <= 0 || bounds.Height <= 0)
				return;

			// 三段式进度：
			//   [0, fade]              滑入（0 → 1）
			//   (fade, fade + hold]    停留（保持 1）
			//   (fade + hold, total]   滑出（1 → 0）
			const int fade = GetFadeFrames();
			float progress;
			if (s_elapsed <= fade)
				progress = static_cast<float>(s_elapsed) / static_cast<float>(fade);
			else if (s_elapsed <= fade + s_hold)
				progress = 1.0f;
			else
				progress = static_cast<float>(s_total - s_elapsed) / static_cast<float>(fade);

			progress = SmoothStep(progress);
			if (progress <= 0.0f)
				return;

			int targetH = bounds.Height * percent / 100;
			if (targetH > bounds.Height / 2)
				targetH = bounds.Height / 2;

			int barH = static_cast<int>(targetH * progress + 0.5f);
			if (barH <= 0)
				return;

			// 上黑幕（从顶部边缘向下展开）
			RectangleStruct top
			{
				bounds.X,
				bounds.Y,
				bounds.Width,
				barH
			};
			// 下黑幕（从底部边缘向上展开）
			RectangleStruct bottom
			{
				bounds.X,
				bounds.Y + bounds.Height - barH,
				bounds.Width,
				barH
			};

			pSurface->FillRect(&top, COLOR_BLACK);
			pSurface->FillRect(&bottom, COLOR_BLACK);
		}

		void ClearAll()
		{
			// （停留帧数已直接存在 TActionClass::Value2，无需清理捕获表。）

			if (s_active)
			{
				s_active = false;
				s_elapsed = 0;
				s_hold = 0;
				s_total = 0;
				FS_LOG("[FallingStars] CinematicBars: 场景清空 → 立即关闭黑幕\n");
			}
		}
	}
}

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class CinematicBarsModule final : public FS::IModule
{
public:
	static CinematicBarsModule& Instance()
	{
		static CinematicBarsModule instance;
		return instance;
	}

	const char* Name() const override { return "CinematicBars"; }

	void OnScenarioClear() override
	{
		FS::CinematicBars::ClearAll();
	}
};

REGISTER_MODULE(CinematicBarsModule)

