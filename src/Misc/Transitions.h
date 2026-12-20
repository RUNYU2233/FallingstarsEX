#pragma once

#include <YRpp.h>

// ===========================================================================
// Transitions（更多转场）—— 触发结果 536
//
//   在【指挥区】（战术视图 DSurface::ViewBounds，不含侧边栏与顶部命令栏）上播放
//   全屏转场特效。参数位只有一位：P1 = 转场类型。
//
//   P1 类型：
//     1 = 渐隐渐显   —— 整块指挥区淡出到黑，再淡回（三角形曲线，smoothstep 缓动）
//     2 = 上下黑屏   —— 纯黑从指挥区顶部向下覆盖满屏，再从顶部向下逐行复原
//     3 = 玻璃碎裂   —— 先冻结【开启瞬间】的指挥区画面，随后画面像玻璃一样
//                       从撞击点放射开裂，碎片（放射裂纹 × 同心环 → 不规则碎块）
//                       向外翻滚**加速**漂移（速度从 0 起、末段最猛），
//                       并在**最后 1 秒内全部移出画面（消失）**；
//                       **碎片缝隙下面露出的是引擎正在绘制的实时指挥区画面**（不是黑底）
//     4 = 雪花屏     —— 早期电视故障：整屏逐像素随机灰噪（电视雪花），
//                       并带若干随机横扫线；噪点密度前段淡入、末段淡出
//     5 = 整屏旋转坠落（抛物线轨迹版）—— 先冻结【开启瞬间】的指挥区画面，
//                       随后整张快照作为**单一刚体**绕一个【固定枢轴】顺时针旋转，
//                       同时整屏中心沿一条【开口向下的抛物线】向右飞、中途微拱、
//                       再加速落向右下角，在 1 秒内（默认 60 帧）完全移出画面；
//                       抛物线右支末端指向【最右下角】，旋转枢轴位于抛物线对称轴左侧。
//                       画面移走后露出的空档是引擎正在绘制的**实时指挥区画面**。
//                       ★ "向右旋转式掉落"：整屏一起转、一起沿抛物线落，非逐块碎裂。
//     6 = 信号干扰   —— 故障画面：每帧随机生成若干条**横向撕裂带**（整条带左右
//                       错位）、若干条**亮/暗扫描线**，让画面呈现出信号不良的
//                       故障感（带的数量与强度随时间淡入淡出）
//     7 = 白场淡出   —— 整屏逐渐变白然后消失：作用在【实时画面】上（不冻结、不快照），
//                       随进度把每个像素按比例向白色混合，p=0 原样、p=1 全白（旧画面被白场
//                       彻底盖掉＝"消失"）；全白后【保留 1 秒】再结束。用 SmoothStep 让
//                       淡入更柔和（[General] TurnBackGroundTime7 可改总时长，默认 180 帧 = 3 秒）
//     8 = 闪电闪烁   —— 全屏动画：模拟【闪电闪光】（不绘制闪电，只模拟强光闪），作用在
//                       【实时画面】上；随进度出现【一次】亮闪，【快入慢出】（attack 窄→瞬间打亮、
//                       decay 宽→缓缓熄灭带余辉），像闪电照亮画面又慢慢暗下后结束
//                       （[General] TurnBackGroundTime8 可改总时长，默认 120 帧 = 2 秒）
//


//   时长：rules 的 [General] TurnBackGroundTimeN（N = 类型 1..8，单位【帧】，
//         60 帧 = 1 秒）。
//         类型 1/2/3/4/6/7 默认 180 帧 = 3 秒；类型 5（整屏旋转坠落）默认 60 帧 = 1 秒；
//         类型 8（闪电闪光）默认 120 帧 = 2 秒。
//         clamp 到 [1, 3600]。
//         例：[General] TurnBackGroundTime1=120  → 类型 1 播放 2 秒。
//             [General] TurnBackGroundTime5=60   → 类型 5 播放 1 秒（更快的旋转坠落）
//             [General] TurnBackGroundTime7=120  → 类型 7 播放 2 秒
//             [General] TurnBackGroundTime8=90   → 类型 8 播放 1.5 秒
//
//   碎裂音效（**仅类型 3**，在画面刚裂开那一帧播一次）：
//         rules 的 [General] TurnBackGroundShatterSound=<音效注册名>
//         （soundmd/soundmo.ini 里注册的 SoundList 名字，默认 "GlassBreak"）。
//         找不到该名字 → 静默不播（有日志），绝不越界。
//
//   渲染时机：与 CinematicBars 共用同一渲染点（GScreenClass::Render 0x4F4583），
//   画在黑幕之上、计数器/字幕/面板之下。
//
//   ★ 类型 3/5 的实现要点：用表面 Lock/Unlock 直接读写 DSurface::Composite 的
//     16bit(RGB565) 像素。
//       - 捕获时把指挥区整块拷进快照（类型 3 还额外逐像素打好碎片 id，只做一次）。
//       - 类型 3 未碎段：把快照原样写回 ＝ 画面冻结；
//         碎裂段（最后 ShatterDriftFrames = 60 帧 = 1 秒）：每个碎片按刚体变换
//         （绕撞击点翻滚 + 径向外推）【前向】把像素搬到新位置；进度按
//         t^ShatterDriftAccel（默认 2 = 匀加速）推进 —— **速度从 0 起**、末段最猛；
//         终点位移取 "画面宽 + 高"（已超过矩形对角线）→ 1 秒后碎片必然全部
//         移出画面＝消失。碎片移开后原位置不被覆盖，露出引擎本帧实时画面。
//       - 类型 5：整屏作为单一刚体做"反向映射"刚体变换（每帧一次仿射：
//         绕固定枢轴 Pp=(cx - RotateDropPivotLeft·w, cy) 顺时针旋转 RotateDropMaxAngle·te，
//         并平移 T(u)：X=te·DriftX·w，Y=te·(DropY·h - 4·ArcHump·h·te·(1-te)) ——
//         即一条开口向下的抛物线：向右飞、中途微拱、末段加速落向右下），用反向映射
//         逐像素从快照采样写入 Composite，未覆盖处保留实时画面；te=1 时整屏已完全
//         出界（＝消失），t=0 时整屏原样写回（＝冻结）。
//     类型 3/4/5/6 都靠 Lock/Unlock 直接读写像素；Lock 失败一律安全跳过，全程有越界保护。
// ===========================================================================

namespace FS
{
	namespace Transitions
	{
		/// <summary>触发结果编号：536（更多转场）。</summary>
		static constexpr int Action_TurnTransitions = 536;

		/// <summary>转场类型（P1）。</summary>
		enum TransitionType
		{
			Type_Fade = 1,          // 渐隐渐显
			Type_VerticalCover = 2, // 从上到下黑屏再从上到下复原
			Type_Shatter = 3,       // 破碎屏幕（冻结 + 玻璃碎裂）
			Type_Snow = 4,          // 电视雪花屏（逐像素随机噪点 + 横扫线）
			Type_Drop = 5,          // 冻结后整屏绕中心顺时针旋转 + 下移坠落
			Type_Glitch = 6,        // 信号干扰（横向撕裂带 + 扫描线）
			Type_WhiteOut = 7,       // 整屏逐渐变白然后消失（白场淡出，作用在实时画面）
			Type_Flash = 8,          // 闪电闪烁 / 闪光（不画闪电，只模拟强光闪，作用在实时画面）
		};

		/// <summary>未配置时长的默认值（帧）：180 = 3 秒（类型 1/2/3/4/6）。</summary>
		static constexpr int DefaultFrames = 180;
		static constexpr int MinFrames = 1;
		static constexpr int MaxFrames = 3600;

		/// <summary>类型 3：碎裂后碎片漂移出画面的时长（帧）：60 = 1 秒。</summary>
		static constexpr int ShatterDriftFrames = 60;

		/// <summary>类型 8：闪电闪光默认时长（帧）：120 = 2 秒（比通用默认快，节奏更利落）。</summary>
		static constexpr int FlashDefaultFrames = 120;

		/// <summary>类型 3：漂移的加速度曲线指数（进度 = t^此值）。
		/// 1 = 匀速；<b>2 = 匀加速（速度从 0 起，默认）</b>；越大起步越慢、末段越猛。</summary>
		static constexpr float ShatterDriftAccel = 2.0f;

		/// <summary>类型 5（整屏旋转坠落）默认时长（帧）：60 = 1 秒。
		/// 可用 rules 的 [General] TurnBackGroundTime5 覆盖。</summary>
		static constexpr int DropDefaultFrames = 60;

		/// <summary>类型 5：坠落过程中整屏顺时针旋转的最大角度（度）。
		/// 配合 RotateDropAccel=2.0（te=t²），末段角速度 = 2·本值（deg/s，t=1=1秒末）。
		/// 本值=1800 → 末段角速度 3600°/s = 20π rad/s（10 圈/秒，明显加速到高速旋转）。
		/// 0 = 纯平移坠落。</summary>
		static constexpr float RotateDropMaxAngle = 1800.0f;

		/// <summary>类型 5：抛物线平移——终点相对起点的【右移】比例（×画面宽）。
		/// 整屏中心沿抛物线向右飞，落点偏向右下；取 &gt;1 保证旋转后也完全出界（无残边）。</summary>
		static constexpr float RotateDropDriftX = 1.3f;

		/// <summary>类型 5：抛物线平移——终点相对起点的【下移】比例（×画面高）。
		/// 与 DriftX 一起把整屏送过最右下角、完全出界（露出实时画面）。</summary>
		static constexpr float RotateDropDropY = 1.8f;

		/// <summary>类型 5：抛物线拱高（×画面高）。整屏中途微微上拱、再加速落向右下，
		/// 形成【开口向下】的抛物线轨迹；0 = 纯直线平移坠落。</summary>
		static constexpr float RotateDropArcHump = 0.5f;

		/// <summary>类型 5：旋转枢轴相对画面中心的【左偏】比例（×画面宽）。
		/// 枢轴固定在 (cx - 此值·w, cy)，位于抛物线对称轴左侧——符合"旋转中心在轴左"。
		/// 0 = 绕画面中心旋转；越大枢轴越偏左、摆动感越强。</summary>
		static constexpr float RotateDropPivotLeft = 0.25f;

		/// <summary>类型 5：时间缓动指数（旋转/平移统一，保证同一刚体）。
		/// 1 = 匀速（线性）；&gt;1 = 起步慢、末段快：速度从 0 起，旋转越到后段越快
		/// （"旋转速度加快"观感）。默认 2.0 = 匀加速。</summary>
		static constexpr float RotateDropAccel = 2.0f;

		/// <summary>类型 4/6：噪点 / 撕裂强度淡入淡出所占的时间比例。</summary>
		static constexpr float NoiseFadeInRatio = 0.10f;   // 前 10% 淡入
		static constexpr float NoiseFadeOutRatio = 0.20f;  // 后 20% 淡出

		/// <summary>类型 6：撕裂带数量的上限（强度 1 时）。</summary>
		static constexpr int GlitchMaxBands = 14;

		/// <summary>处理动作 536（启动转场并计时）。</summary>
		void HandleAction(TActionClass* pAction);

		/// <summary>每帧绘制（由共享渲染点 GScreenClass::Render 调用）。</summary>
		void RenderAll();

		/// <summary>场景重载/清空时立即结束转场并释放快照。</summary>
		void ClearAll();

		/// <summary>当前是否启用（供调试与模块自测）。</summary>
		bool IsEnabled();
	}
}
