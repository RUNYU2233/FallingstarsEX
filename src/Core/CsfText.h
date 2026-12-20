#pragma once

// ---------------------------------------------------------------------------
// CSF 文本约定展开
//
// Red Alert 2 的 CSF 字符串里，'#' 与 '$' 不是普通可见字符，而是控制约定：
//   '#' → 一个空格（半角）
//   '$' → 换行
// 说明：引擎把 CSF 原文交给 UI 绘制时才做这层展开；而自定义绘制
// （DSurface::DrawText 单行）拿到的仍是原始文本，必须自己展开，否则
// 玩家看到的是字面的 '#' / '$'。
//
// 两个入口的差别只在于"换行"怎么处理：
//   Expand          —— 多行面（面板正文、字幕），'$' 展开成真正的换行符；
//   ExpandSingleLine—— 单行面（计数器、页面名、状态行），遇到 '$' 直接截断，
//                      避免把多余的行画到面外。要空格请用 '#'。
//
// 本文件仅依赖标准库，可在任意翻译单元安全包含（不牵入 YRpp）。
// ---------------------------------------------------------------------------

#include <string>
#include <cwchar>
#include <cstddef>

namespace FS
{
	namespace CsfText
	{

		/// <summary>按 CSF 约定展开为多行文本：'#'→空格，'$'→换行。</summary>
		inline std::wstring Expand(const wchar_t* pText)
		{
			if (!pText)
				return std::wstring();

			std::wstring out;
			out.reserve(std::wcslen(pText));
			for (const wchar_t* p = pText; *p; ++p)
			{
				switch (*p)
				{
				case L'#': out.push_back(L' ');  break;
				case L'$': out.push_back(L'\n'); break;
				default:  out.push_back(*p);     break;
				}
			}
			return out;
		}

		inline std::wstring Expand(const std::wstring& text)
		{
			return Expand(text.c_str());
		}

		/// <summary>展开为单行文本：'#'→空格，遇到 '$' 即截断（只保留第一行）。</summary>
		inline std::wstring ExpandSingleLine(const wchar_t* pText)
		{
			if (!pText)
				return std::wstring();

			std::wstring out;
			out.reserve(std::wcslen(pText));
			for (const wchar_t* p = pText; *p; ++p)
			{
				if (*p == L'$')           // 单行面：换行符之后的内容丢弃
					break;
				if (*p == L'#')
				{
					out.push_back(L' ');
					continue;
				}
				out.push_back(*p);
			}
			return out;
		}

		inline std::wstring ExpandSingleLine(const std::wstring& text)
		{
			return ExpandSingleLine(text.c_str());
		}

	} // namespace CsfText
} // namespace FS
