// 必须先 windows.h 再 #undef DrawText，才能引入 YRpp（见 Panel.h 顶部说明）。
#include <windows.h>
#undef DrawText

#include "Panel.h"

#include <Core/Logging.h>
#include <Core/Macro.h>
#include <Core/CsfText.h>   // CSF 文本约定：'#'=空格，'$'=换行
#include <Core/DrawHelpers.h> // FS::Draw::Rgb565
#include <GadgetClass.h>
#include <WWMouseClass.h>
#include <StringTable.h>
#include <VocClass.h>
#include <RulesClass.h>

#include <vector>
#include <string>
#include <cstring>
#include <Core/Module.h>

// ===========================================================================
// Panel —— 任务面板 / 信息面板（画在 DSurface::Composite 上）
//
// ★ 按钮实现照抄 Phobos：继承引擎 GadgetClass
//   参照 Phobos/src/Ext/Sidebar/SWSidebar/SWButtonClass.{h,cpp}
// ★ 鼠标坐标用游戏内部坐标 WWMouseClass::Instance->XY1
//   参照 Phobos/src/Misc/MessageColumn.cpp:1087
// ★ map INI 读取入口：复用 UnitCounter 已在用的 0x7275D0
//   （TriggerTypeClass::LoadFromINIList，__fastcall 入口 ECX=地图 CCINIClass*，实测必执行）。
//   注册机制照抄 Phobos Enumerable::LoadFromINIList（先主节列名、再读 [名] 子节）。
//
// INI 规格（map 文件）——【最简可用】只要写两样即可，无需 [PageTypes]：
//   [MissionBrief0]                 ; 页面子节（小节名 = 引用里写的名字）
//   UIName=Name:MissionBrief0       ; CSF 键名 → 选择项显示名（有它即视为真实页面）
//   Page.CSF=Text:MissionBrief0     ; CSF 键名 → 正文
//   [MissionPages]                  ; 任务面板引用（按 1=,2=,... 列出子节名）
//   1=MissionBrief0
//   2=MissionBrief1
//   [InformationPages]              ; 信息面板引用
//   1=MissionBrief1
// 【可选】显式注册表（与 Phobos [BannerTypes] 同构，用于统一排序/集中管理）：
//   [PageTypes]
//   0=MissionBrief0
//   1=MissionBrief1
// 触发：531 解锁指定页面 / 532 消除(锁定)指定页面
//   参数 P1（数值栏1）= 全局页面注册序号 idx（见 LoadFromINI 日志 "注册页面 ... (idx=N)"）
//   参数 P2（数值栏2）= 面板指定：1=任务面板, 2=信息面板
//
// 【任务页面】在页面小节里加 IsMission=yes → 该页正文下方显示一条【任务状态行】：
//   未接取（灰） / 进行中（金） / 任务完成：<文本>（绿） / 任务失败：<文本>（红）
//   完成文本四条（可写 CSF 键名，也可直接写文本；找不到 CSF 条目时按直接文本显示）：
//     CompleteStandardEasy   / CompleteStandardNormal
//     CompleteStandardHard   / CompleteFailed
//   ★ 由于状态行会与正文争夺高度，任务页面的正文可用行数会自动少一行。
// 触发（任务状态）：
//   533 接取 / 取消接取任务 —— P1=页面 idx；P2=1 接取（未接取→进行中）/ 2 取消（→未接取）
//   534 任务结算（完成 / 失败）—— P1=完成文本选择 1=Easy 2=Normal 3=Hard 4=Failed；
//                                 P2=1 成功（绿字）/ 2 失败（红字）
//       ★ 只有"已接取（进行中）"的任务页面才响应 534；未接取 / 已结算的页面不受影响。
// ===========================================================================

namespace FS
{
	namespace Panel
	{
		// -------------------------------------------------------------------
		// 数据
		// -------------------------------------------------------------------
		struct PageDef
		{
			char Id[64];        // 小节名（唯一标识）
			char UIName[80];    // CSF 键名：选择项名称
			char PageCSF[80];   // CSF 键名：页面正文
			bool Literal;       // true=直接显示 LiteralName/LiteralBody（演示页），不走 CSF
			wchar_t LiteralName[80];
			wchar_t LiteralBody[256];

			// ---- 任务页面（词条 IsMission=yes）----
			//   为 true 时，本页正文下方显示一条【任务状态行】：
			//   未接取 / 进行中 / 任务完成（绿）/ 任务失败（红）。
			bool IsMission;             // 是否任务页面
			char CompleteEasy[160];     // 完成文本（简单）→ CSF 键名或直接文本
			char CompleteNormal[160];   // 完成文本（普通）
			char CompleteHard[160];     // 完成文本（困难）
			char CompleteFailed[160];   // 失败文本
			// 运行期任务状态（由触发结果 533 / 534 驱动；场景切换随 s_pages 一起清空）
			int  MissionState;          // 见 MissionStateEnum
			int  MissionTextSel;        // 1..4：使用上面哪一条完成文本
			bool MissionSuccess;        // true=完成(绿) false=失败(红)
		};

		// 任务状态（页面级，全局唯一：不区分任务面板 / 信息面板）
		enum MissionStateEnum
		{
			MS_NotAccepted = 0,   // 未接取（默认）
			MS_InProgress  = 1,   // 进行中（触发结果 533 接取后）
			MS_Completed   = 2,   // 完成（触发结果 534 + P2=1）
			MS_Failed      = 3,   // 失败（触发结果 534 + P2=2）
		};

		static std::vector<PageDef>  s_pages;          // 按 [PageTypes] 顺序注册
		static std::vector<int>      s_refs[2];        // 0=任务面板 1=信息面板 引用的页面索引
		static std::vector<bool>     s_unlocked[2];    // 各页面在对应面板是否解锁

		static bool s_open = false;
		static int  s_page = 1;              // 1=任务面板 2=信息面板
		static int  s_scroll[2]  = { 0, 0 }; // 列表滚动偏移
		static int  s_sel[2]     = { -1, -1 }; // 当前选中的页面索引
		static int  s_detailPage[2] = { 0, 0 }; // 正文分页：当前页码（按面板）

		// 正文里的可跳转热区（每帧重建）
		struct LinkHot { RectangleStruct rect; int target; };
		static std::vector<LinkHot> s_links;

		// 滑块拖动
		static bool s_dragThumb = false;
		static int  s_dragLastY = 0;        // 抓取 thumb 时的鼠标 Y（相对拖动用）
		static int  s_dragLastScroll = 0;   // 抓取时的滚动位置
		// ★ 调试用：默认解锁全部页面，便于测试选择功能。正式发布请设为 false。
		static const bool kDebugUnlockAll = false;

		// 解锁提示（toast）：某页面首次解锁时，在常驻开关按钮【上方】弹出
		//   "有新的情报解锁"，播放提示音，3 秒后自动消失。
		static DWORD s_toastStart = 0;             // GetTickCount() 触发时刻（0=不显示）
		static const DWORD s_toastDuration = 3000;  // 显示时长（毫秒）
		static const wchar_t* s_toastText = L"有新的情报解锁";

		// -------------------------------------------------------------------
		// 颜色：YR 用 RGB565
		// -------------------------------------------------------------------
		// 8:8:8 → 5:6:5 由公共库 Core/DrawHelpers.h 提供（原先此处有一份私有副本，
		// 与 ColoredSubtitle 里的实现逐字节相同）。
		using FS::Draw::Rgb565;
		static const COLORREF kWhite     = Rgb565(255, 255, 255);
		static const COLORREF kBtnFace   = Rgb565(58, 68, 96);
		static const COLORREF kBtnHover  = Rgb565(92, 108, 148);
		static const COLORREF kBtnActive = Rgb565(48, 122, 204);
		static const COLORREF kCloseRed  = Rgb565(198, 44, 44);
		static const COLORREF kCloseHov  = Rgb565(232, 70, 70);
		static const COLORREF kGrey      = Rgb565(120, 120, 120);
		// 任务状态行颜色（用户指定：成功=绿，失败=红）
		static const COLORREF kMissionOk    = Rgb565(64, 224, 96);    // 完成：绿
		static const COLORREF kMissionBad   = Rgb565(232, 72, 72);    // 失败：红
		static const COLORREF kMissionDoing = Rgb565(232, 200, 96);   // 进行中：金

		// -------------------------------------------------------------------
		// 绘制辅助
		// -------------------------------------------------------------------
		static void DrawBorder(DSurface* s, const RectangleStruct& r, COLORREF c)
		{
			RectangleStruct top { r.X, r.Y, r.Width, 1 };
			RectangleStruct bot { r.X, r.Y + r.Height - 1, r.Width, 1 };
			RectangleStruct lft { r.X, r.Y, 1, r.Height };
			RectangleStruct rgt { r.X + r.Width - 1, r.Y, 1, r.Height };
			s->FillRect(&top, c); s->FillRect(&bot, c);
			s->FillRect(&lft, c); s->FillRect(&rgt, c);
		}

		static void DrawCenteredText(DSurface* s, const wchar_t* t, const RectangleStruct& r, COLORREF c)
		{
			RectangleStruct dim = Drawing::GetTextDimensions(t, { 0, 0 }, 0, 0, 0);
			int x = r.X + (r.Width - dim.Width) / 2;
			int y = r.Y + (r.Height - dim.Height) / 2;
			if (x < r.X) x = r.X;
			if (y < r.Y) y = r.Y;
			s->DrawText(t, x, y, c);
		}

		// ★ 半透明文字（引擎只提供不透明 DrawText / 半透明 FillRectTrans，
		//   没有"半透明 DrawText"，故这里自己做逐像素 alpha 混合）：
		//   ① Lock 保存文字区域底图 → Unlock；
		//   ② 用"哨兵色"填满该区域 + 不透明画出文字（此时区域内只有两种颜色）；
		//   ③ 再 Lock：文字像素 = 与①保存的底色按 opacity 混合；其余像素 = 还原底色。
		//   → 结果就是"真实 50% 半透明"，可叠加在任意背景上。
		//   依赖 YR 点阵字体无抗锯齿（文字像素严格等于给定色），故按等值判定。
		//   opacity 取 0-255（128≈50%）。
		static void DrawTextTranslucent(DSurface* s, const wchar_t* text, int x, int y, COLORREF color, int opacity)
		{
			if (!s || !text || !text[0] || opacity <= 0)
				return;
			if (opacity > 255) opacity = 255;

			RectangleStruct dim = Drawing::GetTextDimensions(text, { 0, 0 }, 0, 0, 0);
			if (dim.Width <= 0 || dim.Height <= 0)
				return;

			// 裁剪到表面范围内
			const int sw = s->GetWidth(), sh = s->GetHeight();
			int rx = x, ry = y;
			if (rx < 0) rx = 0;
			if (ry < 0) ry = 0;
			int rw = dim.Width, rh = dim.Height;
			if (x + rw > sw) rw = sw - rx;
			if (y + rh > sh) rh = sh - ry;
			if (rw <= 0 || rh <= 0)
				return;

			const int pitchW = s->GetPitch() / static_cast<int>(sizeof(unsigned short));

			// ① 保存底图
			std::vector<unsigned short> bg(static_cast<size_t>(rw) * rh);
			{
				unsigned short* base = static_cast<unsigned short*>(s->Lock(rx, ry));
				if (!base) return;
				for (int yy = 0; yy < rh; ++yy)
					memcpy(&bg[static_cast<size_t>(yy) * rw], base + static_cast<size_t>(yy) * pitchW,
					       static_cast<size_t>(rw) * sizeof(unsigned short));
				s->Unlock();
			}

			// ② 哨兵色铺底 + 不透明画字
			RectangleStruct region { rx, ry, rw, rh };
			const COLORREF sentinel = Rgb565(1, 2, 3);   // 近黑、不会与文字色/灰底撞色
			s->FillRect(&region, sentinel);
			s->DrawText(text, x, y, color);

			// ③ 逐像素：文字色 → 与底色混合；其余 → 还原底色
			{
				unsigned short* base = static_cast<unsigned short*>(s->Lock(rx, ry));
				if (!base) return;
				for (int yy = 0; yy < rh; ++yy)
				{
					unsigned short* row = base + static_cast<size_t>(yy) * pitchW;
					const unsigned short* bgRow = &bg[static_cast<size_t>(yy) * rw];
					for (int xx = 0; xx < rw; ++xx)
					{
						if (row[xx] == color)   // 文字像素 → 按 opacity 与底色混合
						{
							const unsigned short bgc = bgRow[xx];
							const int r = (color >> 11) & 0x1F, g = (color >> 5) & 0x3F, b = color & 0x1F;
							const int br = (bgc >> 11) & 0x1F, bg2 = (bgc >> 5) & 0x3F, bb = bgc & 0x1F;
							const int nr = br + ((r - br) * opacity) / 255;
							const int ng = bg2 + ((g - bg2) * opacity) / 255;
							const int nb = bb + ((b - bb) * opacity) / 255;
							row[xx] = static_cast<unsigned short>((nr << 11) | (ng << 5) | nb);
						}
						else                    // 背景像素 → 还原
						{
							row[xx] = bgRow[xx];
						}
					}
				}
				s->Unlock();
			}
		}

		// 未选中页面时，面板中心显示的半透明水印（50% 透明）
		static const wchar_t* s_watermark = L"该版作者:RUNYU2233,未经许可不许乱传，版本号CE0.02";
		static const int s_watermarkOpacity = 128;   // ≈50% 半透明


		// 测子串宽度（用于下划线定位）：取前 n 个字符
		static int TextWidthN(const wchar_t* text, int n)
		{
			static wchar_t tmp[512];
			if (n <= 0) return 0;
			const int maxN = static_cast<int>(sizeof(tmp) / sizeof(wchar_t)) - 1;
			if (n > maxN) n = maxN;
			wcsncpy(tmp, text, n);
			tmp[n] = L'\0';
			return Drawing::GetTextDimensions(tmp, { 0, 0 }, 0, 0, 0).Width;
		}

		static const wchar_t* CSF(const char* key)
		{
			if (!key || !key[0])
				return L"";
			const wchar_t* p = StringTable::LoadString(key);
			return p ? p : L"";
		}

		// -------------------------------------------------------------------
		// CSF 文本的“空格短句”约定（'#' = 一个空格，'$' = 换行）由共享的
		// Core/CsfText.h 统一实现，见该文件顶部说明：
		//   多行面（本模块的页面正文）→ FS::CsfText::Expand
		//   单行面（页面名称 / 任务状态行）→ FS::CsfText::ExpandSingleLine
		//   ★ 要空格一律用 '#'；'$' 只表示换行，不会被当作空格。
		// -------------------------------------------------------------------

		// 页面名称：演示页直接返回字面量，否则走 CSF 键名解析（再展开 #/$）
		static std::wstring GetPageName(const PageDef& p)
		{
			if (p.Literal)
				return p.LiteralName[0] ? CsfText::ExpandSingleLine(p.LiteralName)
				                        : std::wstring(L"???");
			return CsfText::ExpandSingleLine(CSF(p.UIName));
		}
		// 页面正文：同上（多行面 → '$' 作换行）
		static std::wstring GetPageBody(const PageDef& p)
		{
			if (p.Literal)
				return p.LiteralBody[0] ? CsfText::Expand(p.LiteralBody) : std::wstring();
			return CsfText::Expand(CSF(p.PageCSF));
		}

		// -------------------------------------------------------------------
		// 任务状态行（词条 IsMission=yes 的页面）
		// -------------------------------------------------------------------
		/// <summary>
		/// 完成 / 失败文本的解析：**先按 CSF 键名查**，查不到（或查询结果就是键名本身）
		/// 就按【直接文本】处理（按系统 ANSI 代码页转宽字符，中文可直接写）。
		/// 返回值指向静态缓冲，调用后立刻使用（每帧单次调用）。
		/// </summary>
		static const wchar_t* ResolveMissionText(const char* raw)
		{
			static wchar_t s_buf[256];
			s_buf[0] = L'\0';
			if (!raw || !raw[0])
				return s_buf;

			const wchar_t* csf = StringTable::LoadString(raw);
			if (csf && csf[0])
			{
				wchar_t key[256] = { 0 };
				MultiByteToWideChar(CP_ACP, 0, raw, -1, key, 255);
				// LoadString 找不到时会原样返回键名 → 这时按直接文本处理
				if (_wcsicmp(csf, key) != 0)
				{
					wcsncpy(s_buf, csf, 255);
					s_buf[255] = L'\0';
					return s_buf;
				}
			}

			MultiByteToWideChar(CP_ACP, 0, raw, -1, s_buf, 255);
			s_buf[255] = L'\0';
			return s_buf;
		}

		/// <summary>取该任务页面当前应显示的完成 / 失败文本（按 MissionTextSel 1..4）。</summary>
		static const char* MissionTextRaw(const PageDef& p)
		{
			switch (p.MissionTextSel)
			{
			case 1:  return p.CompleteEasy;
			case 2:  return p.CompleteNormal;
			case 3:  return p.CompleteHard;
			default: return p.CompleteFailed;
			}
		}

		/// <summary>
		/// 组合任务状态行文本（完成文本【合并进状态行】）：
		///   未接取 → "任务状态：未接取"
		///   进行中 → "任务状态：进行中"
		///   完成   → "任务完成：&lt;CompleteStandardXxx 文本&gt;"
		///   失败   → "任务失败：&lt;CompleteFailed 文本&gt;"
		/// </summary>
		static const wchar_t* BuildMissionStatusText(const PageDef& p)
		{
			static wchar_t s_line[400];
			switch (p.MissionState)
			{
			case MS_InProgress:
				wcscpy(s_line, L"任务状态：进行中");
				break;
			case MS_Completed:
			case MS_Failed:
			{
				// 完成文本同样支持 CSF 的 #/$ 约定（单行面 → 两者都按空格处理）
				const std::wstring txt = CsfText::ExpandSingleLine(ResolveMissionText(MissionTextRaw(p)));
				swprintf(s_line, 399, L"%s：%s",
					(p.MissionState == MS_Completed) ? L"任务完成" : L"任务失败",
					txt.c_str());
				break;
			}
			default:
				wcscpy(s_line, L"任务状态：未接取");
				break;
			}
			return s_line;
		}

		/// <summary>任务状态行颜色：完成=绿 / 失败=红 / 进行中=金 / 未接取=灰。</summary>
		static COLORREF MissionStatusColor(const PageDef& p)
		{
			switch (p.MissionState)
			{
			case MS_Completed:  return kMissionOk;
			case MS_Failed:     return kMissionBad;
			case MS_InProgress: return kMissionDoing;
			default:            return kGrey;
			}
		}

		// 单字符宽度缓存（避免每帧对长文本反复调用 GetTextDimensions）。
		// 用简单静态数组做近似 LRU 缓存：下表 = 字符 % 容量。
		static int CharWidth(wchar_t ch)
		{
			const int CAP = 256;
			static wchar_t keys[CAP] = { 0 };
			static int    vals[CAP] = { 0 };
			const int idx = static_cast<unsigned short>(ch) % CAP;
			if (keys[idx] == ch && vals[idx] > 0)
				return vals[idx];
			wchar_t tmp[2] = { ch, L'\0' };
			const int w = Drawing::GetTextDimensions(tmp, { 0, 0 }, 0, 0, 0).Width;
			keys[idx] = ch;
			vals[idx] = w > 0 ? w : 1;
			return vals[idx];
		}

		// 自动换行：先把正文按 \n 拆成段落（硬换行），再对每段按 maxW 做
		// 贪心换行（优先在空格处断，否则按字符断）。返回所有显示行。
		static std::vector<std::wstring> WrapText(const wchar_t* text, int maxW)
		{
			std::vector<std::wstring> out;
			if (!text || !text[0] || maxW <= 0)
				return out;
			const wchar_t* p = text;
			while (true)
			{
				const wchar_t* nl = wcschr(p, L'\n');
				const wchar_t* segEnd = nl ? nl : (p + wcslen(p));

				// 该段落（可能为空，表示空行）
				std::wstring cur;
				int curW = 0;
				for (const wchar_t* q = p; q < segEnd; ++q)
				{
					const wchar_t ch = *q;
					const int cw = CharWidth(ch);
					// 行已满且当前字符不是行首 → 折行
					if (curW + cw > maxW && !cur.empty())
					{
						out.push_back(cur);
						// 若断点前是空格，作为软换行吃掉，不留在新行首
						if (ch == L' ')
						{
							cur.clear(); curW = 0;
							continue;
						}
						cur.clear(); curW = 0;
					}
					cur.push_back(ch);
					curW += cw;
				}
				if (!cur.empty())
					out.push_back(cur);
				else if (segEnd == p)   // 空段落（连续 \n）→ 保留一个空显示行
					out.push_back(std::wstring());

				if (!nl) break;
				p = nl + 1;
			}
			return out;
		}

		// -------------------------------------------------------------------
		// 按钮（Phobos 风格：GadgetClass 派生）
		// -------------------------------------------------------------------
		class PanelButton : public GadgetClass
		{
		public:
			enum class Id : int { Toggle = 0, Close = 1, Page1 = 2, Page2 = 3 };

			PanelButton(Id id, int x, int y, int w, int h, const wchar_t* text)
				: GadgetClass(x, y, w, h, GadgetFlag::LeftPress, false)
				, BtnId(id), Text(text), Hovering(false), IsActive(false)
			{ }

			virtual bool Draw(bool forced) override;
			virtual bool Action(GadgetFlag flags, DWORD* pKey, KeyModifier modifier) override;
			virtual void OnMouseEnter() override { this->Hovering = true; }
			virtual void OnMouseLeave() override { this->Hovering = false; }

			Id            BtnId;
			const wchar_t* Text;
			bool          Hovering;
			bool          IsActive;
		};

		static PanelButton* s_btnToggle = nullptr;
		static PanelButton* s_btnClose  = nullptr;
		static PanelButton* s_btnPage1  = nullptr;
		static PanelButton* s_btnPage2  = nullptr;

		bool PanelButton::Draw(bool forced)
		{
			if (!forced || this->Disabled)
				return false;
			const auto pSurface = DSurface::Composite;
			if (!pSurface)
				return false;

			RectangleStruct rect { this->X, this->Y, this->Width, this->Height };
			ColorStruct shadow { 0, 0, 0 };
			pSurface->FillRectTrans(&rect, &shadow, 70);

			COLORREF face = kBtnFace;
			if (this->Hovering)
				face = (this->BtnId == Id::Close) ? kCloseHov : kBtnHover;
			else if (this->IsActive)
				face = kBtnActive;
			else if (this->BtnId == Id::Close)
				face = kCloseRed;

			pSurface->FillRect(&rect, face);
			DrawBorder(pSurface, rect, this->Hovering ? kWhite : kBtnFace);
			DrawCenteredText(pSurface, this->Text, rect, kWhite);
			return true;
		}

		bool PanelButton::Action(GadgetFlag flags, DWORD* pKey, KeyModifier modifier)
		{
			if (!(flags & GadgetFlag::LeftPress))
				return false;
			if (RulesClass::Instance)
				VocClass::PlayGlobal(RulesClass::Instance->GUIBuildSound, 0x2000, 1.0f);

			switch (this->BtnId)
			{
			case Id::Toggle: s_open = !s_open;
				FS_LOG("[FallingStars] Panel: 开关按钮 → 面板%s\n", s_open ? "打开" : "关闭"); break;
			case Id::Close: s_open = false;
				FS_LOG("[FallingStars] Panel: 关闭按钮 → 面板关闭\n"); break;
			case Id::Page1: s_page = 1; s_detailPage[0] = 0;
				FS_LOG("[FallingStars] Panel: 切换到任务面板\n"); break;
			case Id::Page2: s_page = 2; s_detailPage[1] = 0;
				FS_LOG("[FallingStars] Panel: 切换到信息面板\n"); break;
			}
			return true;
		}

		// -------------------------------------------------------------------
		// INI 读取（Phobos 风格）
		// -------------------------------------------------------------------
		static int FindPageIndex(const char* id)
		{
			for (size_t i = 0; i < s_pages.size(); ++i)
				if (_stricmp(s_pages[i].Id, id) == 0)
					return static_cast<int>(i);
			return -1;
		}

		// 读取【任务页面】词条（IsMission / CompleteStandardEasy|Normal|Hard|Failed）。
		//   一律用 ReadString 判"键是否存在"（返回长度 > 0 才算有），
		//   这样地图 INI 与 MISSIONMD.INI 合并时不会用空值把先读到的内容覆盖掉。
		static void ReadMissionKeys(CCINIClass* pINI, const char* id, PageDef& def)
		{
			if (!pINI || !id || !id[0])
				return;

			char tmp[160] = { 0 };

			// IsMission=yes → 该页是任务页面（正文下方显示任务状态行）
			tmp[0] = '\0';
			if (pINI->ReadString(id, "IsMission", "", tmp, sizeof(tmp)) > 0 && tmp[0])
			{
				def.IsMission = (_stricmp(tmp, "yes") == 0
					|| _stricmp(tmp, "true") == 0
					|| _stricmp(tmp, "1") == 0);
				FS_LOG("[FallingStars] Panel: [%s] IsMission=%s\n", id, def.IsMission ? "yes" : "no");
			}

			const struct { const char* Key; char* Dst; size_t Cap; } kMap[4] = {
				{ "CompleteStandardEasy",   def.CompleteEasy,   sizeof(def.CompleteEasy)   },
				{ "CompleteStandardNormal", def.CompleteNormal, sizeof(def.CompleteNormal) },
				{ "CompleteStandardHard",   def.CompleteHard,   sizeof(def.CompleteHard)   },
				{ "CompleteFailed",         def.CompleteFailed, sizeof(def.CompleteFailed) },
			};
			for (int i = 0; i < 4; ++i)
			{
				tmp[0] = '\0';
				if (pINI->ReadString(id, kMap[i].Key, "", tmp, sizeof(tmp)) > 0 && tmp[0])
				{
					strncpy(kMap[i].Dst, tmp, kMap[i].Cap - 1);
					kMap[i].Dst[kMap[i].Cap - 1] = '\0';
					FS_LOG("[FallingStars] Panel: [%s] %s=%s\n", id, kMap[i].Key, tmp);
				}
			}
		}

		// 读取某面板的引用列表。
		// ★ 自动注册：若引用的 id 子节含 UIName（即真实页面定义），则直接登记该页面，
		//   无需再写 [PageTypes] 注册表（与 Phobos Enumerable::LoadFromINIList
		//   的"先主节列名、再读 [名] 子节"思路一致，只是把注册与引用合并）。
		//   去重，避免地图与 MISSIONMD 合并时重复。
		static void ReadRefs(CCINIClass* pINI, const char* section, std::vector<int>& out, const char* srcLabel)
		{
			if (!pINI)
				return;
			const int n = pINI->GetKeyCount(section);
			FS_LOG("[FallingStars] Panel: [%s][%s] GetKeyCount=%d\n", srcLabel, section, n);
			for (int i = 0; i < n; ++i)
			{
				const char* key = pINI->GetKeyName(section, i);
				char id[64] = { 0 };
				if (pINI->ReadString(section, key, "", id, sizeof(id)) <= 0 || !id[0])
					continue;

				int idx = FindPageIndex(id);
				if (idx < 0)
				{
					// 子节存在且含 UIName → 视为真实页面，自动登记
					char ui[80] = { 0 };
					pINI->ReadString(id, "UIName", "", ui, sizeof(ui));
					if (ui[0])
					{
						PageDef def {};
						strncpy(def.Id, id, sizeof(def.Id) - 1);
						strncpy(def.UIName, ui, sizeof(def.UIName) - 1);
						pINI->ReadString(id, "Page.CSF", "", def.PageCSF, sizeof(def.PageCSF));
						ReadMissionKeys(pINI, id, def);   // ★ 任务页面词条
						idx = static_cast<int>(s_pages.size());
						s_pages.push_back(def);
						s_unlocked[0].push_back(false);
						s_unlocked[1].push_back(false);
						FS_LOG("[FallingStars] Panel: [%s] 自动注册页面 id=%s (idx=%d) UIName=%s Page.CSF=%s\n",
						       srcLabel, id, idx, def.UIName, def.PageCSF);
					}
					else
					{
						FS_LOG("[FallingStars] Panel: [%s][%s] 引用了未定义的页面 '%s'（子节无 UIName）\n",
						       srcLabel, section, id);
						continue;
					}
				}

				// 已注册的页面：再补读任务词条（地图 INI 与 MISSIONMD.INI 合并时
				// 允许把 IsMission / 完成文本写在其中任意一个来源里）。
				if (idx >= 0 && idx < static_cast<int>(s_pages.size()))
					ReadMissionKeys(pINI, id, s_pages[idx]);

				bool dup = false;
				for (size_t k = 0; k < out.size(); ++k)
					if (out[k] == idx) { dup = true; break; }
				if (!dup)
					out.push_back(idx);
			}
		}

		// 读取显式注册表 [PageTypes]（0=小节名）。【可选】不写也能用
		// （引用子节含 UIName 时由 ReadRefs 自动注册）。
		// 与 Phobos Enumerable::LoadFromINIList 的 [主节] 注册完全同构。
		static void ReadRegistry(CCINIClass* pINI, const char* srcLabel)
		{
			if (!pINI)
				return;
			const bool present = (pINI->GetSection("PageTypes") != nullptr);
			FS_LOG("[FallingStars] Panel: [%s] [PageTypes] 小节存在=%d\n", srcLabel, (int)present);
			if (!present)
				return;
			const int n = pINI->GetKeyCount("PageTypes");
			FS_LOG("[FallingStars] Panel: [%s][PageTypes] GetKeyCount=%d\n", srcLabel, n);
			for (int i = 0; i < n; ++i)
			{
				const char* key = pINI->GetKeyName("PageTypes", i);
				char id[64] = { 0 };
				const int got = pINI->ReadString("PageTypes", key, "", id, sizeof(id));
				if (got <= 0 || !id[0])
					continue;
				if (FindPageIndex(id) >= 0)
				{
					FS_LOG("[FallingStars] Panel: [%s]   跳过重复页面 '%s'\n", srcLabel, id);
					continue;
				}
				PageDef def {};
				strncpy(def.Id, id, sizeof(def.Id) - 1);
				pINI->ReadString(id, "UIName",   "", def.UIName,   sizeof(def.UIName));
				pINI->ReadString(id, "Page.CSF", "", def.PageCSF,  sizeof(def.PageCSF));
				ReadMissionKeys(pINI, id, def);   // ★ 任务页面词条
				const int idx = static_cast<int>(s_pages.size());
				s_pages.push_back(def);
				s_unlocked[0].push_back(false);
				s_unlocked[1].push_back(false);
				FS_LOG("[FallingStars] Panel: [%s]   注册页面 id=%s (idx=%d) UIName=%s Page.CSF=%s\n",
				       srcLabel, def.Id, idx, def.UIName, def.PageCSF);
			}
		}

		// ===================================================================
		// 面板总开关：[FallingStars] PanelEnabled（默认 yes）
		//   写 no ⇒ 本模块整体停用（不注册 / 不绘制 / 不响应触发 / 不弹提示）。
		// ===================================================================
		static bool s_enabled = true;

		/// <summary>读 [FallingStars] PanelEnabled。返回 1=开 0=关 -1=没写。</summary>
		static int ReadEnabledFlag(CCINIClass* pINI)
		{
			if (!pINI || IsBadReadPtr(pINI, sizeof(void*)))
				return -1;
			char buf[32] = { 0 };
			if (pINI->ReadString(PanelSection, PanelEnabledKey, "", buf, sizeof(buf)) > 0 && buf[0])
			{
				return (_stricmp(buf, "no") == 0
					|| _stricmp(buf, "false") == 0
					|| _stricmp(buf, "0") == 0) ? 0 : 1;
			}
			return -1;
		}

		/// <summary>面板功能是否启用（供其它模块/钩子查询）。</summary>
		bool IsEnabled() { return s_enabled; }

		void LoadFromINI(CCINIClass* pINI)
		{
			FS_LOG("[FallingStars] Panel: === LoadFromINI 开始 pINI=%p ===\n", (void*)pINI);

			// ★ 校验：栈偏移取到的指针是否有效。若 IsBadReadPtr 命中 → 说明
			//   LEA_STACK 偏移不对（会拿到野指针），必须立刻返回避免崩溃。
			if (!pINI || IsBadReadPtr(pINI, sizeof(void*)))
			{
				FS_LOG("[FallingStars] Panel: !! pINI 无效（栈偏移可能不对），放弃读取\n");
				return;
			}

			// 校验 2：地图 INI 必定含 [Basic]，用它的键数确认指针确为地图 INI
			const int basicN = pINI->GetKeyCount("Basic");
			FS_LOG("[FallingStars] Panel: 校验 [Basic] 键数=%d（>0 表示 pINI 确为地图 INI）\n", basicN);

			s_pages.clear();
			s_refs[0].clear();
			s_refs[1].clear();
			s_unlocked[0].clear();
			s_unlocked[1].clear();
			s_scroll[0] = s_scroll[1] = 0;
			s_sel[0] = s_sel[1] = -1;
			s_open = false;

			// ---- 0) ★ 面板总开关（默认开）----
			//   [FallingStars] PanelEnabled=no  ⇒ 本功能【完全关闭】：
			//   不注册页面、不注入演示页、不绘制任何东西（含常驻开关按钮）、
			//   不响应触发结果 531/532、不弹解锁提示。
			//   读取优先级（与 Phobos 同文件原则一致 —— 全局配置就待在
			//   RA2MD.INI / MO 下即 RA2MO.ini，和 [Phobos] 同处一文件）：
			//     RA2MD.INI（全局总闸，INI_RA2MD）> 地图 INI > MISSIONMD.INI；
			//     都没写 = 开启。
			const int globalFlag = ReadEnabledFlag(&CCINIClass::INI_RA2MD); // RA2MD.INI / RA2MO.ini（全局）
			CCINIClass iniFlag {};
			iniFlag.LoadFromFile("MISSIONMD.INI");
			const int mdFlag   = ReadEnabledFlag(&iniFlag);
			const int mapFlag  = ReadEnabledFlag(pINI);
			int resolved = -1;
			if (globalFlag >= 0)      resolved = globalFlag;  // 全局总闸最高优先
			else if (mapFlag >= 0)    resolved = mapFlag;     // 单图覆盖
			else if (mdFlag >= 0)     resolved = mdFlag;      // 全局任务缺省
			s_enabled = (resolved >= 0) ? (resolved == 1) : true;

			if (!s_enabled)
			{
				FS_LOG("[FallingStars] Panel: 面板功能已关闭（[FallingStars] PanelEnabled=no，"
					"全局RA2MD=%s 地图=%s MISSIONMD=%s）→ 不注册页面、不绘制、不响应触发\n",
					(globalFlag >= 0) ? (globalFlag ? "yes" : "no") : "未设置",
					(mapFlag >= 0) ? (mapFlag ? "yes" : "no") : "未设置",
					(mdFlag >= 0) ? (mdFlag ? "yes" : "no") : "未设置");
				s_pages.clear();
				s_refs[0].clear();
				s_refs[1].clear();
				s_unlocked[0].clear();
				s_unlocked[1].clear();
				s_open = false;
				s_toastStart = 0;
				return;
			}

			// 1) 显式注册表 [PageTypes]（可选，匹配 Phobos 主节注册）
			ReadRegistry(pINI, "地图INI");

			// 2) 合并 MISSIONMD.INI（全局配置，不会被地图编辑器擦除；与地图里写的去重合并）
			CCINIClass iniMd {};
			iniMd.LoadFromFile("MISSIONMD.INI");
			ReadRegistry(&iniMd, "MISSIONMD.INI");

			// 3) 读引用：引用的子节含 UIName 时会自动注册为页面（无需写 [PageTypes]）
			ReadRefs(pINI, "MissionPages",     s_refs[0], "地图INI");
			ReadRefs(pINI, "InformationPages", s_refs[1], "地图INI");
			ReadRefs(&iniMd, "MissionPages",     s_refs[0], "MISSIONMD.INI");
			ReadRefs(&iniMd, "InformationPages", s_refs[1], "MISSIONMD.INI");

			// ★ 未注册任何页面时，注入演示页：两个面板各显示一个"演示页面"选项
			//   （含演示内容），方便在不写 INI 的情况下也能看到面板效果。
			if (s_pages.empty())
			{
				FS_LOG("[FallingStars] Panel: 未注册任何页面 → 注入演示页面\n");
				PageDef demo {};
				demo.Literal = true;
				wcsncpy(demo.LiteralName, L"演示页面",
				        sizeof(demo.LiteralName) / sizeof(wchar_t) - 1);
				demo.LiteralName[(sizeof(demo.LiteralName) / sizeof(wchar_t)) - 1] = L'\0';
				const wchar_t* demoText =
					L"这是演示页面（Demo）。\n"
					L"当在地图 INI 的 [PageTypes] 注册页面后，\n"
					L"这里会显示你定义的任务 / 信息内容。\n"
					L"触发结果 531 / 532 可解锁对应面板页面。";
				wcsncpy(demo.LiteralBody, demoText,
				        sizeof(demo.LiteralBody) / sizeof(wchar_t) - 1);
				demo.LiteralBody[(sizeof(demo.LiteralBody) / sizeof(wchar_t)) - 1] = L'\0';

				s_pages.push_back(demo);
				s_unlocked[0].push_back(true);
				s_unlocked[1].push_back(true);
				s_refs[0].push_back(0);   // 任务面板引用演示页
				s_refs[1].push_back(0);   // 信息面板引用演示页
				s_sel[0] = 0;
				s_sel[1] = 0;
			}

		// ★ 调试：默认解锁全部页面（仅用于测试选择/点击功能；正式发布把上面的
		//   kDebugUnlockAll 置 false 即可恢复"需触发解锁"的正常行为）。
		if (kDebugUnlockAll)
		{
			for (size_t i = 0; i < s_unlocked[0].size(); ++i) s_unlocked[0][i] = true;
			for (size_t i = 0; i < s_unlocked[1].size(); ++i) s_unlocked[1][i] = true;
			FS_LOG("[FallingStars] Panel: 调试模式：默认解锁全部页面(%d个)\n",
			       static_cast<int>(s_pages.size()));
		}

		FS_LOG("[FallingStars] Panel: === 读取结束 页面=%d 任务引用=%d 信息引用=%d ===\n",
		       static_cast<int>(s_pages.size()),
		       static_cast<int>(s_refs[0].size()),
		       static_cast<int>(s_refs[1].size()));

		// 任务页面清单（便于核对 idx 与词条读取）
		for (size_t i = 0; i < s_pages.size(); ++i)
		{
			if (!s_pages[i].IsMission)
				continue;
			FS_LOG("[FallingStars] Panel: 任务页面 idx=%d id=%s 完成文本[简单=%s 普通=%s 困难=%s 失败=%s]\n",
			       static_cast<int>(i), s_pages[i].Id,
			       s_pages[i].CompleteEasy[0] ? s_pages[i].CompleteEasy : "(无)",
			       s_pages[i].CompleteNormal[0] ? s_pages[i].CompleteNormal : "(无)",
			       s_pages[i].CompleteHard[0] ? s_pages[i].CompleteHard : "(无)",
			       s_pages[i].CompleteFailed[0] ? s_pages[i].CompleteFailed : "(无)");
		}
		}

		// 解锁指定面板的固定页面（index=全局页面序号；panelId: 1=任务面板, 2=信息面板）。
		// ★ 仅当该页此前在此面板为锁定态时，才播提示音 + 弹 toast（避免重复触发反复响）。
		void UnlockPage(int panelId, int index)
		{
			if (!s_enabled)
				return;                     // ★ 总开关关闭：不响应触发
			const int p = (panelId == 2) ? 1 : 0;   // 1=任务面板, 2=信息面板
			if (index < 0 || index >= static_cast<int>(s_pages.size())
				|| index >= static_cast<int>(s_unlocked[p].size()))
			{
				FS_LOG("[FallingStars] Panel: 解锁失败 越界 panelId=%d index=%d\n", panelId, index);
				return;
			}

			const bool wasLocked = !s_unlocked[p][index];
			s_unlocked[p][index] = true;

			if (wasLocked)
			{
				// 提示音：复用 ColoredSubtitle 的 [RulesClass+0x6AC] 音效
				//   （与触发结果 11 / 动作 526 的"消息提示音"完全一致）。
				if (RulesClass::Instance)
				{
					const int snd = *(const int*)(
						reinterpret_cast<const char*>(RulesClass::Instance) + 0x6AC);
					VocClass::PlayGlobal(snd, 0x2000, 1.0f);
					FS_LOG("[FallingStars] Panel: 解锁提示音 snd=%d\n", snd);
				}
				// 弹出 toast（常驻开关按钮上方，3 秒后消失）
				s_toastStart = GetTickCount();
				FS_LOG("[FallingStars] Panel: 弹出解锁提示 toast\n");
			}

			FS_LOG("[FallingStars] Panel: 解锁页面 panelId=%d index=%d id=%s\n",
			       panelId, index, s_pages[index].Id);
		}

		// 消除 / 锁定指定面板的固定页面（index=全局页面序号）：在该面板重新隐藏，
		// 并取消其选中（避免残留显示）。无提示音。
		void RemovePage(int panelId, int index)
		{
			if (!s_enabled)
				return;                     // ★ 总开关关闭：不响应触发
			const int p = (panelId == 2) ? 1 : 0;   // 1=任务面板, 2=信息面板
			if (index < 0 || index >= static_cast<int>(s_pages.size())
				|| index >= static_cast<int>(s_unlocked[p].size()))
			{
				FS_LOG("[FallingStars] Panel: 消除失败 越界 panelId=%d index=%d\n", panelId, index);
				return;
			}
			s_unlocked[p][index] = false;
			if (s_sel[p] == index)
				s_sel[p] = -1;   // 取消选中，防止详情区残留显示
			FS_LOG("[FallingStars] Panel: 消除页面 panelId=%d index=%d id=%s\n",
			       panelId, index, s_pages[index].Id);
		}

		// 接取 / 取消接取任务（触发结果 533）：未接取 ⇄ 进行中。
		// ★ 只有"进行中"的任务才允许被触发结果 534 结算（完成 / 失败）。
		void AcceptMission(int index, bool accept)
		{
			if (!s_enabled)
				return;                     // ★ 总开关关闭：不响应触发
			if (index < 0 || index >= static_cast<int>(s_pages.size()))
			{
				FS_LOG("[FallingStars] Panel: 任务接取失败 越界 index=%d（已注册页面=%d）\n",
				       index, static_cast<int>(s_pages.size()));
				return;
			}

			PageDef& p = s_pages[index];
			if (!p.IsMission)
			{
				FS_LOG("[FallingStars] Panel: [%s] 不是任务页面（IsMission=no）→ 忽略接取\n", p.Id);
				return;
			}

			if (accept)
			{
				if (p.MissionState == MS_NotAccepted)
				{
					p.MissionState  = MS_InProgress;
					p.MissionSuccess = false;
					FS_LOG("[FallingStars] Panel: [%s] 任务接取 → 进行中\n", p.Id);
				}
				else
				{
					FS_LOG("[FallingStars] Panel: [%s] 任务状态=%d（已接取或已结算）→ 接取忽略\n",
					       p.Id, p.MissionState);
				}
			}
			else
			{
				p.MissionState   = MS_NotAccepted;
				p.MissionTextSel = 0;
				p.MissionSuccess = false;
				FS_LOG("[FallingStars] Panel: [%s] 取消接取 → 未接取\n", p.Id);
			}
		}

		// 任务结算（触发结果 534）：把所有【已接取（进行中）】的任务页面标记为 完成 / 失败。
		//   textSel=1..4 → CompleteStandardEasy / Normal / Hard / Failed 的文本；
		//   success=true → 状态行绿字"任务完成"，false → 红字"任务失败"。
		// ★ 未接取 / 已结算的页面一律不受影响（用户要求：只有接取的任务才生效）。
		void CompleteMission(int textSel, bool success)
		{
			if (!s_enabled)
				return;                     // ★ 总开关关闭：不响应触发
			if (textSel < 1 || textSel > 4)
			{
				FS_LOG("[FallingStars] Panel: 任务结算 P1=%d 越界（应为 1..4）→ 按 4(失败文本) 处理\n", textSel);
				textSel = 4;
			}

			int n = 0;
			for (size_t i = 0; i < s_pages.size(); ++i)
			{
				PageDef& p = s_pages[i];
				if (!p.IsMission || p.MissionState != MS_InProgress)
					continue;
				p.MissionState   = success ? MS_Completed : MS_Failed;
				p.MissionTextSel = textSel;
				p.MissionSuccess = success;
				++n;
				FS_LOG("[FallingStars] Panel: [%s] 任务结算 → %s（文本 P1=%d）\n",
				       p.Id, success ? "完成" : "失败", textSel);
			}

			FS_LOG("[FallingStars] Panel: 任务结算动作完成 生效页面=%d（P1=%d P2=%s）\n",
			       n, textSel, success ? "成功(绿)" : "失败(红)");
		}

		void ClearAll()
		{
			s_pages.clear();
			s_refs[0].clear();
			s_refs[1].clear();
			s_unlocked[0].clear();
			s_unlocked[1].clear();
			s_scroll[0] = s_scroll[1] = 0;
			s_sel[0] = s_sel[1] = -1;
			s_open = false;
			s_toastStart = 0;   // 重置解锁提示（切场景时不再残留）
		}

		// -------------------------------------------------------------------
		// 自定义动作（531 / 532 / 533 / 534）
		//
		// 由 UnitCounter.cpp 的 Hook 1（0x7265C0 FireActions）按动作号转交进来。
		// 参数布局：
		//   Value2 = 动作行 P1（LoadFromINI 钩子捕获，引擎本身不写该字段）
		//   Value  = 动作行 P2（数值模式下 atoi 结果）
		// -------------------------------------------------------------------
		void HandleAction(int actionId, TActionClass* pAction, TriggerClass* /*pTrigger*/)
		{
			if (!pAction)
				return;

			switch (actionId)
			{
			case Action_UnlockPage:
			case Action_RemovePage:
			{
				const int idx      = static_cast<int>(pAction->Value2);   // P1：页面 idx
				const int panelRaw = static_cast<int>(pAction->Value);    // P2：面板指定
				const int panelId  = (panelRaw == 2) ? 2 : 1;             // 1=任务, 2=信息
				FS_LOG("[FallingStars] Panel: 收到页面动作 kind=%d unlock=%d panel=%d index=%d\n",
					actionId, (actionId == Action_UnlockPage) ? 1 : 0, panelId, idx);

				if (actionId == Action_UnlockPage)
					UnlockPage(panelId, idx);
				else
					RemovePage(panelId, idx);
				break;
			}
			case Action_AcceptMission:
			{
				const int idx  = static_cast<int>(pAction->Value2);   // P1：页面 idx
				const int mode = static_cast<int>(pAction->Value);    // P2：1=接取, 2=取消
				FS_LOG("[FallingStars] Panel: 收到任务接取动作 idx=%d mode=%d\n", idx, mode);
				AcceptMission(idx, mode != 2);
				break;
			}
			case Action_CompleteMission:
			{
				// 只对"已接取（进行中）"的任务页面生效（CompleteMission 内部判断）。
				const int textSel = static_cast<int>(pAction->Value2);  // P1：完成文本选择
				const int state   = static_cast<int>(pAction->Value);   // P2：1=成功, 2=失败
				FS_LOG("[FallingStars] Panel: 收到任务结算动作 P1=%d P2=%d\n", textSel, state);
				CompleteMission(textSel, state != 2);
				break;
			}
			default:
				break;
			}
		}

		// -------------------------------------------------------------------
		// 每帧：布局 + 命中 + 绘制
		// -------------------------------------------------------------------
		void RenderAll()
		{
			if (!s_enabled)
				return;                     // ★ 总开关关闭：一个像素都不画

			DSurface* pSurface = DSurface::Composite;
			if (!pSurface)
				return;
			const int screenW = pSurface->GetWidth();
			const int screenH = pSurface->GetHeight();
			if (screenW <= 0 || screenH <= 0)
				return;
			const RectangleStruct& vb = DSurface::ViewBounds;
			if (vb.Width <= 0 || vb.Height <= 0)
				return;

			static bool s_inited = false;
			if (!s_inited)
			{
				s_inited = true;
				s_btnToggle = new PanelButton(PanelButton::Id::Toggle, 0, 0, 88, 24, L"打开面板");
				s_btnClose  = new PanelButton(PanelButton::Id::Close,  0, 0, 20, 20, L"X");
				s_btnPage1  = new PanelButton(PanelButton::Id::Page1,  0, 0, 96, 28, L"任务面板");
				s_btnPage2  = new PanelButton(PanelButton::Id::Page2,  0, 0, 96, 28, L"信息面板");
			}

			// 布局
			const int tglW = 88, tglH = 24;
			s_btnToggle->SetPosition(vb.X + 8, vb.Y + vb.Height - tglH - 8); // 左下角常驻开关
			s_btnToggle->SetDimension(tglW, tglH);
			s_btnToggle->Text = s_open ? L"关闭面板" : L"打开面板";
			s_btnToggle->Disabled = false;

			const int pw = vb.Width / 2, ph = vb.Height / 2;
			const int px = vb.X + (vb.Width - pw) / 2;
			const int py = vb.Y + (vb.Height - ph) / 2;

			const int btnW = 96, btnH = 28;
			s_btnClose->SetPosition(px + pw - 26, py + 6);
			s_btnClose->SetDimension(20, 20);
			s_btnPage1->SetPosition(px + 12, py + 34);
			s_btnPage1->SetDimension(btnW, btnH);
			s_btnPage2->SetPosition(px + 12 + btnW + 10, py + 34);
			s_btnPage2->SetDimension(btnW, btnH);

			s_btnPage1->IsActive = (s_page == 1);
			s_btnPage2->IsActive = (s_page == 2);
			s_btnClose->Disabled = !s_open;
			s_btnPage1->Disabled = !s_open;
			s_btnPage2->Disabled = !s_open;

			// 鼠标（游戏内部坐标）
			int mx = -1, my = -1;
			if (WWMouseClass::Instance)
			{
				mx = WWMouseClass::Instance->XY1.X;
				my = WWMouseClass::Instance->XY1.Y;
			}

			static bool s_prevDown = false;
			const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			const bool clicked = down && !s_prevDown;
			s_prevDown = down;
			if (!down)
				s_dragThumb = false;

			// gadget 命中（后加入的在上层）
			PanelButton* list[4];
			int n = 0;
			if (s_open)
			{
				list[n++] = s_btnPage1;
				list[n++] = s_btnPage2;
				list[n++] = s_btnClose;
			}
			list[n++] = s_btnToggle;

			PanelButton* pHit = nullptr;
			for (int i = n - 1; i >= 0; --i)
			{
				PanelButton* g = list[i];
				if (g->Disabled) continue;
				if (mx >= g->X && mx < g->X + g->Width && my >= g->Y && my < g->Y + g->Height)
				{
					pHit = g;
					break;
				}
			}
			for (int i = 0; i < n; ++i)
			{
				PanelButton* g = list[i];
				if (g == pHit && !g->Hovering) g->OnMouseEnter();
				else if (g != pHit && g->Hovering) g->OnMouseLeave();
			}

			bool consumed = false;
			if (clicked && pHit)
			{
				pHit->Action(GadgetFlag::LeftPress, nullptr, KeyModifier::None);
				consumed = true;
			}

			// ---- 面板主体 ----
			s_links.clear();
			if (s_open)
			{
				const int pi = (s_page == 2) ? 1 : 0;
				const std::vector<int>& refs = s_refs[pi];
				const std::vector<bool>& unlocked = s_unlocked[pi];

				RectangleStruct panel { px, py, pw, ph };
				ColorStruct dark { 0, 0, 0 };
				pSurface->FillRectTrans(&panel, &dark, 85);
				DrawBorder(pSurface, panel, kWhite);

				// 列表区 / 滑块 / 详情区
				const int listX = px + 12;
				const int listY = py + 34 + btnH + 12;
				const int listW = pw * 35 / 100;
				const int listH = ph - (34 + btnH + 12) - 12;
				const int trackW = 8;
				const int detailX = listX + listW + trackW + 8;
				const int detailW = (px + pw - 12) - detailX;

				RectangleStruct listRect { listX, listY, listW, listH };
				pSurface->FillRectTrans(&listRect, &dark, 60);
				DrawBorder(pSurface, listRect, kBtnFace);

				const int itemH = 20;
				const int visible = listH / itemH;
				const int maxScroll = (refs.size() > static_cast<size_t>(visible))
					? static_cast<int>(refs.size()) - visible : 0;
				if (s_scroll[pi] > maxScroll) s_scroll[pi] = maxScroll;
				if (s_scroll[pi] < 0) s_scroll[pi] = 0;

				// 列表项
				for (int i = 0; i < visible; ++i)
				{
					const int ri = s_scroll[pi] + i;
					if (ri >= static_cast<int>(refs.size())) break;
					const int pageIdx = refs[ri];
					const int y = listY + i * itemH;

					if (s_sel[pi] == pageIdx)
					{
						RectangleStruct hl { listX + 2, y + 1, listW - 4, itemH - 2 };
						pSurface->FillRect(&hl, kBtnActive);
					}

					const std::wstring name = (pageIdx < static_cast<int>(unlocked.size()) && unlocked[pageIdx])
						? GetPageName(s_pages[pageIdx]) : std::wstring(L"???");
					pSurface->DrawText(name.c_str(), listX + 6, y + 2, kWhite);

					// 点击列表项 → 选中（仅解锁的可查看）
					RectangleStruct row { listX + 2, y, listW - 4, itemH };
					if (clicked && !consumed && mx >= row.X && mx < row.X + row.Width
						&& my >= row.Y && my < row.Y + row.Height)
					{
					const bool ok = (pageIdx < static_cast<int>(unlocked.size()) && unlocked[pageIdx]);
					if (ok)
					{
						// ★ 切换选中：点已选中的同一页 → 取消选中（回到"未选择"态，显示水印）
						if (s_sel[pi] == pageIdx)
						{
							s_sel[pi] = -1;
							s_detailPage[pi] = 0;
							FS_LOG("[FallingStars] Panel: 取消选中页面 id=%s\n", s_pages[pageIdx].Id);
						}
						else
						{
							s_sel[pi] = pageIdx;
							s_detailPage[pi] = 0;   // 切换页面 → 正文回到第一页
							FS_LOG("[FallingStars] Panel: 选中页面 id=%s\n", s_pages[pageIdx].Id);
						}
					}
						else
						{
							FS_LOG("[FallingStars] Panel: 页面未解锁 id=%s\n", s_pages[pageIdx].Id);
						}
						consumed = true;
					}
				}

			// 滑块：轨道 + thumb。交互抄 Phobos MessageScrollClass::Clicked：
			//   · 点 thumb → 抓拽（记录 LastY/LastScroll，按鼠标 Y 位移实时滚动）
			//   · 点轨道（非 thumb）→ 跳转到点击位置（page jump）
			//   · 按住拖动 → 相对拖拽
			RectangleStruct track { listX + listW + 2, listY, trackW, listH };
			pSurface->FillRect(&track, kGrey);
			DrawBorder(pSurface, track, kWhite);

			const int contentH = static_cast<int>(refs.size()) * itemH;
			int thumbH = (contentH > listH)
				? (listH * listH / (contentH > 0 ? contentH : 1)) : listH;
			if (thumbH < 12) thumbH = 12;
			const int th = thumbH;
			const int travel = listH - th;
			const int thumbY = listY + (maxScroll > 0
				? (travel * s_scroll[pi] / maxScroll) : 0);
			RectangleStruct thumb { track.X, thumbY, trackW, th };
			pSurface->FillRect(&thumb, kBtnHover);
			DrawBorder(pSurface, thumb, kWhite);

			const bool inTrack = (mx >= track.X && mx <= track.X + track.Width
				&& my >= track.Y && my <= track.Y + track.Height);
			const bool onThumb = (my >= thumbY && my <= thumbY + th);
			if (clicked && !consumed && inTrack)
			{
				if (onThumb && travel > 0)
				{
					// 抓住 thumb：记录起点准备拖动
					s_dragThumb = true;
					s_dragLastY = my;
					s_dragLastScroll = s_scroll[pi];
					FS_LOG("[FallingStars] Panel: 滑块抓住 thumb scroll=%d\n", s_scroll[pi]);
				}
				else if (travel > 0)
				{
					// 点轨道（非 thumb）→ 跳转到点击位置（page jump）
					int t = maxScroll * (my - track.Y - th / 2) / travel;
					if (t < 0) t = 0;
					if (t > maxScroll) t = maxScroll;
					s_scroll[pi] = t;
					s_dragThumb = true;
					s_dragLastY = my;
					s_dragLastScroll = t;
					FS_LOG("[FallingStars] Panel: 滑块点击轨道跳转 scroll=%d\n", t);
				}
				consumed = true;
			}
			// 按住拖动（对应 Phobos 的 LeftHeld 分支，按相对位移滚动）
			if (s_dragThumb && travel > 0)
			{
				int offset = maxScroll * (my - s_dragLastY) / travel;
				int t = s_dragLastScroll + offset;
				if (t < 0) t = 0;
				if (t > maxScroll) t = maxScroll;
				s_scroll[pi] = t;
			}

			// 详情区：正文（自动换行 + 分页）+ 下划线跳转 + 翻页按钮
			RectangleStruct detail { detailX, listY, (detailW > 0 ? detailW : 0), listH };
			if (detail.Width > 0)
			{
				pSurface->FillRectTrans(&detail, &dark, 60);
				DrawBorder(pSurface, detail, kBtnFace);

				const int sel = s_sel[pi];
				if (sel >= 0 && sel < static_cast<int>(s_pages.size()))
				{
					const std::wstring body = GetPageBody(s_pages[sel]);

					// ---- 自动换行 + 分页 ----
					const int pad   = 8;
					const int lineH = 18;
					const int btnRowH = 24;                 // 底部翻页按钮行预留高度
					// ★ 任务页面：正文下方再预留一条【任务状态行】
					//   （完成 / 进行中 / 未接取 / 失败；完成与失败的文本合并进该行）
					const bool selIsMission = s_pages[sel].IsMission;
					const int statusH = selIsMission ? (lineH + 6) : 0;
					const int maxW  = detail.Width - pad * 2;
					int innerH = detail.Height - pad * 2 - btnRowH - statusH;
					if (innerH < lineH) innerH = lineH;
					const int linesPerPage = innerH / lineH;

					const std::vector<std::wstring> lines = WrapText(body.c_str(), maxW);
					const int totalLines = static_cast<int>(lines.size());
					const int totalPages = (totalLines > 0)
						? (totalLines + linesPerPage - 1) / linesPerPage : 1;
					if (s_detailPage[pi] >= totalPages) s_detailPage[pi] = totalPages - 1;
					if (s_detailPage[pi] < 0)            s_detailPage[pi] = 0;

					const int startLine = s_detailPage[pi] * linesPerPage;
					for (int li = 0; li < linesPerPage; ++li)
					{
						const int idx = startLine + li;
						if (idx >= totalLines) break;
						const int y = detail.Y + pad + li * lineH;
						const std::wstring& ln = lines[idx];
						pSurface->DrawText(ln.c_str(), detail.X + pad, y, kWhite);

						// 下划线跳转：在本显示行内查找其它已解锁页面 UIName
						for (size_t k = 0; k < s_pages.size(); ++k)
						{
							if (static_cast<int>(k) == sel) continue;
							if (k >= unlocked.size() || !unlocked[k]) continue;
							const std::wstring nm = GetPageName(s_pages[k]);
							if (nm.empty()) continue;

							const wchar_t* pos = wcsstr(ln.c_str(), nm.c_str());
							if (!pos) continue;

							const int off = static_cast<int>(pos - ln.c_str());
							const int x0 = detail.X + pad + TextWidthN(ln.c_str(), off);
							const int w  = Drawing::GetTextDimensions(nm.c_str(), { 0, 0 }, 0, 0, 0).Width;
							RectangleStruct uline { x0, y + 14, w, 1 };
							pSurface->FillRect(&uline, kWhite);

							RectangleStruct hot { x0, y, w, lineH };
							s_links.push_back({ hot, static_cast<int>(k) });

							if (clicked && !consumed && mx >= hot.X && mx < hot.X + hot.Width
								&& my >= hot.Y && my < hot.Y + hot.Height)
							{
								s_sel[pi] = static_cast<int>(k);
								FS_LOG("[FallingStars] Panel: 下划线跳转到 id=%s\n", s_pages[k].Id);
								consumed = true;
							}
						}
					}

					// ---- 翻页按钮（详情区右下角）----
					const int bh = 18, gap = 4, btnPadX = 12;
					const int by = detail.Y + detail.Height - btnRowH + (btnRowH - bh) / 2;
					// 按钮宽度按文字实际宽度自适应，保证"上一页/下一页"不超出边框
					const int bwPrev = Drawing::GetTextDimensions(L"上一页", { 0, 0 }, 0, 0, 0).Width + btnPadX;
					const int bwNext = Drawing::GetTextDimensions(L"下一页", { 0, 0 }, 0, 0, 0).Width + btnPadX;
					const int nextX = detail.X + detail.Width - pad - bwNext;
					const int prevX = nextX - gap - bwPrev;

					const bool canPrev = (s_detailPage[pi] > 0);
					const bool canNext = (s_detailPage[pi] < totalPages - 1);

					// 上一页
					RectangleStruct rPrev { prevX, by, bwPrev, bh };
					pSurface->FillRect(&rPrev, canPrev ? kBtnFace : kGrey);
					DrawBorder(pSurface, rPrev, kWhite);
					DrawCenteredText(pSurface, L"上一页", rPrev, canPrev ? kWhite : kBtnFace);

					// 下一页
					RectangleStruct rNext { nextX, by, bwNext, bh };
					pSurface->FillRect(&rNext, canNext ? kBtnFace : kGrey);
					DrawBorder(pSurface, rNext, kWhite);
					DrawCenteredText(pSurface, L"下一页", rNext, canNext ? kWhite : kBtnFace);

					// 页码指示（在详情区底部整行水平居中；区域过窄时退到按钮左侧避免重叠）
					wchar_t pg[32] = { 0 };
					swprintf(pg, 31, L"%d / %d", s_detailPage[pi] + 1, totalPages);
					const int pgW = Drawing::GetTextDimensions(pg, { 0, 0 }, 0, 0, 0).Width;
					int pgX = detail.X + (detail.Width - pgW) / 2;      // 以详情区水平中线居中
					const int pgRightLimit = prevX - gap;
					if (pgX + pgW > pgRightLimit) pgX = pgRightLimit - pgW;
					if (pgX < detail.X + pad)     pgX = detail.X + pad;
					RectangleStruct rInd { pgX, by, pgW, bh };
					DrawCenteredText(pSurface, pg, rInd, kWhite);

					// 翻页点击
					if (clicked && !consumed)
					{
						if (canPrev && mx >= rPrev.X && mx < rPrev.X + rPrev.Width
							&& my >= rPrev.Y && my < rPrev.Y + rPrev.Height)
						{
							--s_detailPage[pi];
							// 点击音效：与面板其它按钮一致（Gadget 按钮的 GUIBuildSound）
							if (RulesClass::Instance)
								VocClass::PlayGlobal(RulesClass::Instance->GUIBuildSound, 0x2000, 1.0f);
							FS_LOG("[FallingStars] Panel: 上一页 → %d/%d\n", s_detailPage[pi] + 1, totalPages);
							consumed = true;
						}
						else if (canNext && mx >= rNext.X && mx < rNext.X + rNext.Width
							&& my >= rNext.Y && my < rNext.Y + rNext.Height)
						{
							++s_detailPage[pi];
							// 点击音效：与面板其它按钮一致（Gadget 按钮的 GUIBuildSound）
							if (RulesClass::Instance)
								VocClass::PlayGlobal(RulesClass::Instance->GUIBuildSound, 0x2000, 1.0f);
							FS_LOG("[FallingStars] Panel: 下一页 → %d/%d\n", s_detailPage[pi] + 1, totalPages);
							consumed = true;
						}
					}

					// ---- ★ 任务状态行（页面下方，词条 IsMission=yes 才画）----
					//   未接取（灰）/ 进行中（金）/ 任务完成：&lt;文本&gt;（绿）/ 任务失败：&lt;文本&gt;（红）。
					//   完成文本由触发结果 534 的 P1 选择（1=Easy 2=Normal 3=Hard 4=Failed）。
					if (selIsMission)
					{
						const PageDef& mp = s_pages[sel];
						const int sy = detail.Y + detail.Height - btnRowH - statusH;
						RectangleStruct sRect { detail.X + pad, sy, detail.Width - pad * 2, statusH - 4 };
						if (sRect.Width > 0 && sRect.Height > 0)
						{
							const COLORREF sc = MissionStatusColor(mp);
							pSurface->FillRect(&sRect, kBtnFace);
							DrawBorder(pSurface, sRect, sc);
							DrawCenteredText(pSurface, BuildMissionStatusText(mp), sRect, sc);
						}
					}
				}
				else
				{
					// 未选中：不画占位文字（改在面板中心显示 50% 半透明水印，见下）
				}
			}
			}

			// ---- 未选中页面：面板中心绘制 50% 半透明水印 ----
			// 画在面板主体之后、按钮之前 → 位于面板上层；因是半透明，列表与边框仍会透出（水印观感）。
			if (s_open)
			{
				const int wpi = (s_page == 2) ? 1 : 0;   // 当前面板：0=任务 1=信息
				if (s_sel[wpi] < 0)
				{
					const RectangleStruct wDim = Drawing::GetTextDimensions(s_watermark, { 0, 0 }, 0, 0, 0);
					const int wX = px + (pw - wDim.Width) / 2;
					const int wY = py + (ph - wDim.Height) / 2;
					DrawTextTranslucent(pSurface, s_watermark, wX, wY, kWhite, s_watermarkOpacity);
				}
			}

			// 按钮画在最上层
			for (int i = 0; i < n; ++i)
				list[i]->Draw(true);

			// ---- 解锁提示 toast：常驻开关按钮【上方】，3 秒后消失 ----
			if (s_toastStart != 0)
			{
				if ((GetTickCount() - s_toastStart) < s_toastDuration)
				{
					const int tglW = 88, tglH = 24;
					const int tglX = vb.X + 8;
					const int tglY = vb.Y + vb.Height - tglH - 8;
					const int tw = 180, th = 24;
					const int tx = tglX;
					const int ty = tglY - th - 4;          // 正好在开关按钮上方
					if (ty >= 0)
					{
						RectangleStruct trect { tx, ty, tw, th };
						ColorStruct tdark { 0, 0, 0 };
						pSurface->FillRectTrans(&trect, &tdark, 210);
						DrawBorder(pSurface, trect, kBtnHover);
						DrawCenteredText(pSurface, s_toastText, trect, kWhite);
					}
				}
				else
				{
					s_toastStart = 0;   // 已过期，复位（避免每帧判断）
				}
			}
		}

	// -------------------------------------------------------------------
	// 点击拦截判定：当前鼠标是否落在我们要独占的区域
	//   - 常驻开关按钮（左下角，无论面板开否都拦，避免点开关时游戏也处理）
	//   - 面板打开时整块面板矩形（内部按钮 / 列表 / 详情 / 滑块都含在内）
	// 命中 -> 由 0x69234b 的 hook 让游戏跳过本次点击（跳 DoNothing 出口 0x6925FC），
	//   彻底修复「点击穿透到游戏」导致的误框选 / 误点选单位。
	// -------------------------------------------------------------------
	static bool InRect(int mx, int my, int x, int y, int w, int h)
	{
		return mx >= x && mx < x + w && my >= y && my < y + h;
	}

	bool ShouldEatClick()
	{
		if (!s_enabled)
			return false;                 // ★ 总开关关闭：不拦截任何点击
		WWMouseClass* m = WWMouseClass::Instance;
		if (!m)
			return false;
		const int mx = m->XY1.X, my = m->XY1.Y;

		const RectangleStruct& vb = DSurface::ViewBounds;
		if (vb.Width <= 0 || vb.Height <= 0)
			return false;

		// 常驻开关按钮（左下角）
		const int tglW = 88, tglH = 24;
		const int tglX = vb.X + 8;
		const int tglY = vb.Y + vb.Height - tglH - 8;
		if (InRect(mx, my, tglX, tglY, tglW, tglH))
			return true;

		// 面板主体（仅打开时拦截）
		if (s_open)
		{
			const int pw = vb.Width / 2, ph = vb.Height / 2;
			const int px = vb.X + (vb.Width - pw) / 2;
			const int py = vb.Y + (vb.Height - ph) / 2;
			if (InRect(mx, my, px, py, pw, ph))
				return true;
		}
		return false;
	}

	}
}

// ---------------------------------------------------------------------------
// 【已废止】曾尝试挂在 0x6870D2（Phobos 0x6870D7 的前一指令）读取地图 INI。
//   实测（2026-09-25 日志）：该点【完全没有触发】，日志里连一条 LoadFromINI
//   都没有 ⇒ 说明这段在这次游戏流程里没走到。
//   ⇒ 改为复用 UnitCounter 已在用的 0x7275D0（TriggerTypeClass::LoadFromINIList），
//     该函数 __fastcall 入口 ECX 即地图 CCINIClass*，且实测一定执行
//     （日志有"清空全部计数器 (场景加载)"为证）。读取调用移到了那里。
//   同地址不能重复挂钩，故只能转发。
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 点击穿透拦截：照抄 Phobos 的 DisplayClass_ProcessClickCoords_SkipOnNewButtons
// 思路（Phobos 挂在 0x692419）。我们改挂 ProcessClick 的 prologue 之后、且未被
// 任何模组占用的 0x69234b（覆盖 mov eax,[ebp]/test eax,eax 共 5 字节，下一条即是
// 原生 jl 0x6925fc），避免与 Phobos / 其它模组在同一偏移冲突。
//   当鼠标落在面板区域或常驻开关按钮上时，让游戏跳到 DoNothing 出口 0x6925FC，
// 不执行任何点击处理，从而彻底阻止点击穿透到框选 / 点选逻辑。
//   关键：必须挂在 prologue 的 sub esp 与 4 次 push 之后，否则跳 DoNothing 时
// 栈帧未建立，pop 错位会崩。0x69234b 已在所有 push 之后，安全。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x69234b, DisplayClass_ProcessClick_SkipOnPanel, 0x5)
{
	if (FS::Panel::ShouldEatClick())
		return 0x6925FC; // DoNothing：本次点击被面板独占，游戏不处理
	return 0;            // 否则照常执行游戏原生点击逻辑
}

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class PanelModule final : public FS::IModule
{
public:
	static PanelModule& Instance()
	{
		static PanelModule instance;
		return instance;
	}

	const char* Name() const override { return "Panel"; }

	void OnScenarioClear() override
	{
		FS::Panel::ClearAll();
	}

	void OnScenarioLoad(CCINIClass* pINI) override
	{
		FS::Panel::LoadFromINI(pINI);
	}
};

REGISTER_MODULE(PanelModule)

