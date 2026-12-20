#pragma once

// ---------------------------------------------------------------------------
// 绘制与数值小工具（无状态、无引擎依赖）
//
// 这些函数原先在 Panel / ColoredSubtitle / CinematicBars / Transitions
// 各自复制了一份，实现逐字节相同。集中到此处后只有一个定义：
//
//   Rgb565      —— 8:8:8 → 16 位 5:6:5，DSurface 的 Lock() 后直接写色值
//   SmoothStep  —— 0..1 平滑插值 t*t*(3-2t)，所有缓动曲线共用
//   Clamp01     —— 把 t 收到 [0,1]
//   ClampInt    —— 整数夹取
//
// 刻意不引 <windows.h>：返回类型用 unsigned int（COLORREF 就是 32 位整数），
// 避免本头文件把 Win32/MFC 头拖进任何包含它的翻译单元。
// ---------------------------------------------------------------------------

namespace FS
{
	namespace Draw
	{

		/// <summary>8:8:8 RGB → 16 位 5:6:5 色值（DSurface 的像素格式）。</summary>
		inline unsigned int Rgb565(int r, int g, int b)
		{
			return (static_cast<unsigned int>(r & 0xF8) << 8)
				| (static_cast<unsigned int>(g & 0xFC) << 3)
				| (static_cast<unsigned int>(b) >> 3);
		}

		/// <summary>0..1 平滑插值：t²(3-2t)。输入先夹到 [0,1]。</summary>
		inline float SmoothStep(float t)
		{
			if (t <= 0.0f) return 0.0f;
			if (t >= 1.0f) return 1.0f;
			return t * t * (3.0f - 2.0f * t);
		}

		inline float Clamp01(float v)
		{
			return (v < 0.0f) ? 0.0f : (v > 1.0f) ? 1.0f : v;
		}

		inline int ClampInt(int v, int lo, int hi)
		{
			return (v < lo) ? lo : (v > hi) ? hi : v;
		}

	} // namespace Draw
} // namespace FS
