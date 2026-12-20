// ---------------------------------------------------------------------------
// DrawMonitor 实现（见 DrawMonitor.h 顶部说明）
// 通用绘制行为监控：统计每帧 render / blit，用于判断某界面是否还在游戏渲染。
// 2026-09-24 清理：移除了简报对话框专用部分（0x65F520 钩点、DlgProc 消息统计），
//                  那些随 BriefingButtons 一并删除。
// ---------------------------------------------------------------------------
#include <windows.h>

#include <Core/Macro.h>
#include <Core/Logging.h>
#include <Core/Module.h>

namespace FS
{
	namespace DrawMonitor
	{
		// 引擎全局屏幕状态（[0xA8EDA0] == 9 时为简报态，仅作参考输出）
		static int* const ScreenState = reinterpret_cast<int*>(0xA8EDA0);

		// 每 3600 帧（约 1 分钟）输出一次心跳。
		// ★ 原为 120 帧（2 秒）：实测会积压后一次性刷出几百行，淹没真正有用的日志。
		static const int HeartbeatFrames = 3600;

		static int s_frames = 0;
		static int s_render = 0;
		static int s_blit = 0;

		// 上一次心跳的快照，用于输出"增量"
		static int s_lastFrames = 0;
		static int s_lastRender = 0;
		static int s_lastBlit = 0;

		void NoteFrame()
		{
			++s_frames;
			if (s_frames % HeartbeatFrames != 0)
				return;

			const int state = *ScreenState;
			FS_LOG("[FallingStars] DrawMonitor: 心跳#%d state=%d | 帧=%d(+%d) render=%d(+%d) blit=%d(+%d)\n",
			       s_frames / HeartbeatFrames, state,
			       s_frames, s_frames - s_lastFrames,
			       s_render, s_render - s_lastRender,
			       s_blit, s_blit - s_lastBlit);

			s_lastFrames = s_frames;
			s_lastRender = s_render;
			s_lastBlit = s_blit;
		}

		void NoteRender()
		{
			++s_render;
		}

		void NoteBlit()
		{
			++s_blit;
		}
	}
}

// ---------------------------------------------------------------------------
// 钩 1：全局帧函数入口（0x623120，5 字节 = call 0x5d4d50）
//   return 0 = 执行被偷走的 call 后继续，不影响引擎。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x623120, DrawMonitor_Frame, 0x5)
{
	FS::DrawMonitor::NoteFrame();
	return 0;
}

// ---------------------------------------------------------------------------
// 钩 2：DoBlit（0x4F4780，7 字节 = sub esp,0x5c ; mov eax,[esp+0x60]）
//   blit 是否仍在增长，直接反映"游戏画面是否还在往屏幕上呈现"。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x4F4780, DrawMonitor_Blit, 0x7)
{
	FS::DrawMonitor::NoteBlit();
	return 0;
}

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class DrawMonitorModule final : public FS::IModule
{
public:
	static DrawMonitorModule& Instance()
	{
		static DrawMonitorModule instance;
		return instance;
	}

	const char* Name() const override { return "DrawMonitor"; }
};

REGISTER_MODULE(DrawMonitorModule)
