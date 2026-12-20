#pragma once

// ---------------------------------------------------------------------------
// FPU 舍入模式守卫（RAII）
//
// 为什么需要：yr 引擎（以及部分第三方 DLL）会把 x87 控制字的舍入模式改成
// 非"就近舍入"（例如向零截断）。而 Debug 版 CRT 的浮点解析函数
// （strtod / atof 内部链）带断言：一旦发现舍入模式不是 FE_TONEAREST，
// 就会触发 _CrtDbgReport 断言框 —— 表现是"读 INI 时莫名弹出断言"或
// "调试版一读浮点键就中断"。
//
// 用法：把浮点解析语句包在守卫的作用域里，离开作用域自动还原：
//
//   {
//       FS::FpuRoundNearestGuard guard;   // 进入：改为就近舍入
//       value = atof(buffer);             // 解析期间保证断言条件成立
//   }                                     // 离开：恢复调用者原来的舍入模式
//
// 注意：只改舍入模式（CW 的 RC 位），不动精度/异常掩码，避免影响引擎
// 自身的浮点行为。
// ---------------------------------------------------------------------------

#include <float.h>

namespace FS
{

	class FpuRoundNearestGuard
	{
	public:
		FpuRoundNearestGuard() noexcept
		{
			unsigned int prev = 0;
			// 成功时 prev 里返回的是【修改前】的控制字
			if (::_controlfp_s(&prev, _RC_NEAR, _MCW_RC) == 0)
			{
				m_prevRound = prev & _MCW_RC;
				m_active = true;
			}
		}

		~FpuRoundNearestGuard() noexcept
		{
			if (m_active)
			{
				unsigned int unused = 0;
				::_controlfp_s(&unused, m_prevRound, _MCW_RC);
			}
		}

		FpuRoundNearestGuard(const FpuRoundNearestGuard&) = delete;
		FpuRoundNearestGuard& operator=(const FpuRoundNearestGuard&) = delete;

	private:
		unsigned int m_prevRound = _RC_NEAR;
		bool m_active = false;
	};

} // namespace FS
