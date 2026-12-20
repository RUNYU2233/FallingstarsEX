// 必须在引入 YRpp 头之前取消 windows.h 的 DrawText 宏：
// 否则 Surface::DrawText 的成员声明会被预处理器改写成 DrawTextW，
// 导致 DSurface::Composite->DrawText(...) 调用报 C2665（与 UnitCounter 同因）。
#include <windows.h>
#undef DrawText

#include "ColoredSubtitle.h"

#include <Core/Module.h>
#include <Core/Logging.h>
#include <Core/Macro.h>
#include <Core/CsfText.h>   // CSF 文本约定：'#'=空格，'$'=换行
#include <Core/DrawHelpers.h> // FS::Draw::Rgb565 / SmoothStep
#include <FallingStars.h>
#include <StringTable.h>
#include <VocClass.h> // 播放触发结果 11 同款提示音
#include <string.h>   // _stricmp / strncpy
#include <stdlib.h>   // atoi（手动整数解析 RGB，避免浮点 strtox 断言）
#include <map>        // [TextEffects] 按注册序号(键)存取
#include <math.h>     // fabsf / fmodf
#include <cwchar>     // wcslen / wcschr

namespace FS
{
	namespace ColoredSubtitle
	{
		std::vector<Entry> Entries;

		// ===================================================================
		// 颜色数学：RGB <-> HSV；由基准 RGB 色相旋转均分 7 色
		// ===================================================================
		static inline unsigned char ClampByte(int v)
		{
			return static_cast<unsigned char>(v < 0 ? 0 : (v > 255 ? 255 : v));
		}

		static void RgbToHsv(float r, float g, float b, float& h, float& s, float& v)
		{
			r /= 255.0f; g /= 255.0f; b /= 255.0f;
			const float mx = (r > g ? (r > b ? r : b) : (g > b ? g : b));
			const float mn = (r < g ? (r < b ? r : b) : (g < b ? g : b));
			const float d = mx - mn;
			v = mx;
			s = (mx <= 0.0f) ? 0.0f : d / mx;
			if (d <= 0.0f) { h = 0.0f; return; }
			if (mx == r)      h = (g - b) / d + (g < b ? 6.0f : 0.0f);
			else if (mx == g) h = (b - r) / d + 2.0f;
			else              h = (r - g) / d + 4.0f;
			h *= 60.0f;
			if (h < 0.0f) h += 360.0f;
			if (h >= 360.0f) h -= 360.0f;
		}

		static void HsvToRgb(float h, float s, float v, float& r, float& g, float& b)
		{
			const float c = v * s;
			const float hp = h / 60.0f;
			const float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
			float rp = 0, gp = 0, bp = 0;
			if      (hp < 1.0f) { rp = c; gp = x; }
			else if (hp < 2.0f) { rp = x; gp = c; }
			else if (hp < 3.0f) { gp = c; bp = x; }
			else if (hp < 4.0f) { gp = x; bp = c; }
			else if (hp < 5.0f) { rp = x; bp = c; }
			else                { rp = c; bp = x; }
			const float m = v - c;
			r = rp + m; g = gp + m; b = bp + m;
		}

		/// <summary>由基准 RGB 生成 7 个色相均布色（Blink[0] 最接近基准）。
		/// 灰阶基准（饱和度≈0）色相旋转无意义 → 回退固定彩虹 7 色。</summary>
		static void BuildBlinkPalette(unsigned char br, unsigned char bg, unsigned char bb,
			unsigned char* oR, unsigned char* oG, unsigned char* oB)
		{
			float h, s, v;
			RgbToHsv(br, bg, bb, h, s, v);
			if (s < 0.12f)
			{
				static const unsigned char rainbow[7][3] = {
					{ 255,  64,  64 }, { 255, 150,  40 }, { 240, 230,  60 },
					{  60, 210,  90 }, {  60, 210, 230 }, {  80, 120, 255 },
					{ 200,  90, 230 } };
				for (int i = 0; i < 7; ++i)
				{ oR[i] = rainbow[i][0]; oG[i] = rainbow[i][1]; oB[i] = rainbow[i][2]; }
				return;
			}
			// 保证渐变鲜明：过低饱和度/亮度兜底抬升
			if (s < 0.40f) s = 0.60f;
			if (v < 0.40f) v = 0.85f; else if (v > 0.97f) v = 0.92f;
			for (int i = 0; i < 7; ++i)
			{
				float hi = h + i * (360.0f / 7.0f);
				if (hi >= 360.0f) hi -= 360.0f;
				float r, g, b;
				HsvToRgb(hi, s, v, r, g, b);
				oR[i] = ClampByte(static_cast<int>(r * 255.0f + 0.5f));
				oG[i] = ClampByte(static_cast<int>(g * 255.0f + 0.5f));
				oB[i] = ClampByte(static_cast<int>(b * 255.0f + 0.5f));
			}
		}

		/// <summary>DrawText 的 COLORREF：YR 固定 16 位 RGB565（红蓝不可互换）。</summary>
		// 实现已收进公共库 Core/DrawHelpers.h（原为 Panel / 本模块各一份副本）。
		using FS::Draw::Rgb565;
		using FS::Draw::SmoothStep;

		// ===================================================================
		// [TextEffects] 注册表（rulesmd.ini，RA2 注册表风格）
		//   [TextEffects]        0=Default  1=Alert ...
		//   [Default]            TextColourRGB / TextBlinking / TextComein
		// ===================================================================
	struct TextEffectsType
	{
		char Name[64] = { 0 };
		unsigned char R = 255, G = 255, B = 255; // TextColourRGB：基准色（不写=白=不染色）
		bool Blinking = false;                   // TextBlinking：是否 7 色平滑渐变（默认 no）
		int  Comein = Comein_None;               // 本效果自带的出场方式（不写=无，改用全局兜底）
	};
	// ★ 字幕出现方式 TextComein 是【全局】设置（写在 [TextEffects] 段），对整条 CSF
	//   生效（所有文字，不论括号），与颜色/括号完全解耦：不写 → 无效果（None）；
	//   只要 INI 里写了 UpToDown/Random/Fading 即可用，不需要定义任何 RGB 颜色值。
	static int s_globalComein = Comein_None;
		static std::map<int, TextEffectsType> s_effects; // 键 = 注册序号（从 1 开始）
		static bool s_effectsLoaded = false;

		// ===================================================================
		// 动画参数：内置默认值 = 旧版硬编码常量；可由「文本效果」节覆盖。
		// 使用前一律经 SanitizeAnim() 做上下限保护 —— 帧数为 0 / 负数会导致
		// 除零、NaN 颜色、每帧无限叠加等崩溃，必须挡住。
		// ===================================================================
		struct AnimCfg
		{
			int BlinkPeriod     = 24; // 7 色渐变一整圈帧数（0.4s @60fps）
			int DecodeFrames    = 30; // Random 故障解码总帧数（0.5s）
			int TypeSpeed       = 1;  // 打字机每字所需帧数
			int FadeIn          = 12; // Fading 淡入帧数
			int FadeOut         = 12; // Fading 淡出帧数
			int TTL             = 0;  // 显示帧数；0 = 沿用 RulesClass+0x14C0 推导
			int UpDownDrop      = 18; // UpToDown 入场起点：锚点上方像素
			int UpDownLine      = 18; // UpToDown 让位下移像素（一个字幕行位）
			int UpDownFadeIn    = 10; // UpToDown 入场淡入帧数
			int UpDownOutFrames = 8;  // UpToDown 让位离场帧数
			int LeaveStep       = 3;  // 非 COD 离场每帧下移像素
			int LineHeight      = 20; // 左上角堆叠行高
		};
		static AnimCfg s_anim;

		/// <summary>把动画参数夹到安全区间。任何 0 帧数都会在渲染里做除数。</summary>
		static void SanitizeAnim()
		{
			if (s_anim.BlinkPeriod < 1)       s_anim.BlinkPeriod = 1;
			if (s_anim.BlinkPeriod > 3600)    s_anim.BlinkPeriod = 3600;
			if (s_anim.DecodeFrames < 1)      s_anim.DecodeFrames = 1;
			if (s_anim.DecodeFrames > 3600)   s_anim.DecodeFrames = 3600;
			if (s_anim.TypeSpeed < 1)         s_anim.TypeSpeed = 1;
			if (s_anim.TypeSpeed > 240)       s_anim.TypeSpeed = 240;
			if (s_anim.FadeIn < 1)            s_anim.FadeIn = 1;
			if (s_anim.FadeIn > 3600)         s_anim.FadeIn = 3600;
			if (s_anim.FadeOut < 1)           s_anim.FadeOut = 1;
			if (s_anim.FadeOut > 3600)        s_anim.FadeOut = 3600;
			if (s_anim.TTL < 0)               s_anim.TTL = 0;
			if (s_anim.TTL > 36000)           s_anim.TTL = 36000;
			if (s_anim.UpDownDrop < 0)        s_anim.UpDownDrop = 0;
			if (s_anim.UpDownDrop > 400)      s_anim.UpDownDrop = 400;
			if (s_anim.UpDownLine < 0)        s_anim.UpDownLine = 0;
			if (s_anim.UpDownLine > 400)      s_anim.UpDownLine = 400;
			if (s_anim.UpDownFadeIn < 1)      s_anim.UpDownFadeIn = 1;
			if (s_anim.UpDownFadeIn > 3600)   s_anim.UpDownFadeIn = 3600;
			if (s_anim.UpDownOutFrames < 1)   s_anim.UpDownOutFrames = 1;
			if (s_anim.UpDownOutFrames > 240) s_anim.UpDownOutFrames = 240;
			if (s_anim.LeaveStep < 0)         s_anim.LeaveStep = 0;
			if (s_anim.LeaveStep > 120)       s_anim.LeaveStep = 120;
			if (s_anim.LineHeight < 8)        s_anim.LineHeight = 8;
			if (s_anim.LineHeight > 200)      s_anim.LineHeight = 200;
		}

		static int ParseTextComein(const char* s)
		{
			if (!s) return Comein_None;
			if (_stricmp(s, "Fading") == 0)   return Comein_Fading;
			if (_stricmp(s, "UpToDown") == 0) return Comein_UpToDown;
			if (_stricmp(s, "Random") == 0)   return Comein_Random;
			return Comein_None;
		}

		/// <summary>剥掉行内 ';' 注释并去掉首尾空白（原地修改）。
		/// ★ 必须做：CCINIClass::ReadString 不剥行内注释，而现网 rules 写成
		///   `1=RedCOD   ; 红色 COD 式字幕`，不剥就会拿整串当效果名去找段，
		///   必然找不到 → 颜色/出场全部回落默认（等于效果失效）。</summary>
		static void CleanToken(char* s)
		{
			if (!s || !s[0]) return;
			char* semi = strchr(s, ';');
			if (semi) *semi = '\0';
			char* b = s;
			while (*b == ' ' || *b == '\t') ++b;
			size_t n = strlen(b);
			while (n > 0 && (b[n - 1] == ' ' || b[n - 1] == '\t')) --n;
			if (b != s) memmove(s, b, n);
			s[n] = '\0';
		}

		/// <summary>读整数：先 ReadString 再 CleanToken + atoi，避免行内注释干扰。</summary>
		static int ReadIntClean(CCINIClass* pINI, const char* sec, const char* key, int def)
		{
			char buf[48] = { 0 };
			if (!pINI || pINI->ReadString(sec, key, "", buf, sizeof(buf)) <= 0 || !buf[0])
				return def;
			CleanToken(buf);
			if (!buf[0]) return def;
			return atoi(buf);
		}

		/// <summary>yes/true/1 → true；其余（含空、no、false、乱写）→ false。</summary>
		static bool ParseBoolStr(const char* s)
		{
			if (!s || !s[0]) return false;
			if (_stricmp(s, "yes") == 0 || _stricmp(s, "true") == 0) return true;
			if (_stricmp(s, "no") == 0 || _stricmp(s, "false") == 0) return false;
			return atoi(s) != 0;
		}

		/// <summary>按英文逗号切分（各段去首尾空白、遇到 ';' 即止），不处理引号 —— INI 值里不会有。</summary>
		static void SplitComma(const char* src, char out[][64], int& count, int maxN)
		{
			count = 0;
			if (!src) return;
			const char* p = src;
			while (count < maxN)
			{
				while (*p == ' ' || *p == '\t') ++p;
				char* o = out[count];
				int w = 0;
				// ';' = 行内注释起点。CCINIClass::ReadString 不会剥掉它
				// （这正是既有 `44=XX,0 ;26` 把 loader 读进注释区的原因），
				// 所以内联值必须自己截断，否则 TextComein 会拿到 "UpToDown ;说明"。
				while (*p && *p != ',' && *p != ';' && w < 63) o[w++] = *p++;
				while (w > 0 && (o[w - 1] == ' ' || o[w - 1] == '\t')) --w;
				o[w] = '\0';
				++count;
				if (*p == ',') { ++p; continue; }
				break;
			}
		}

		/// <summary>以「同名效果段」为基线填充颜色/闪烁/出场。
		/// 段不存在 → 保持 白 / 不闪 / None（与 ReadString 的默认值语义一致）。</summary>
		static void FillFromSection(CCINIClass* pINI, const char* name, TextEffectsType& e)
		{
			e.R = 255; e.G = 255; e.B = 255;
			e.Blinking = false;
			e.Comein = Comein_None;
			if (!pINI || !name || !name[0] || !pINI->GetSection(name))
				return;

			// TextColourRGB=R,G,B（0-255）。手动整数解析：引擎可能改过 FPU 舍入模式，
			// Debug CRT 的浮点解析会断言 "unexpected rounding mode"。
			char rgbbuf[40] = { 0 };
			pINI->ReadString(name, "TextColourRGB", "255,255,255", rgbbuf, sizeof(rgbbuf));
			int rgbv[3] = { 255, 255, 255 };
			const char* s = rgbbuf;
			for (int ci = 0; ci < 3 && *s; ++ci)
			{
				rgbv[ci] = atoi(s);
				while (*s && *s != ',') ++s;
				if (*s == ',') ++s;
			}
			e.R = ClampByte(rgbv[0]); e.G = ClampByte(rgbv[1]); e.B = ClampByte(rgbv[2]);

			e.Blinking = pINI->ReadBool(name, "TextBlinking", false);

			char cb[24] = { 0 };
			pINI->ReadString(name, "TextComein", "None", cb, sizeof(cb));
			e.Comein = ParseTextComein(cb);
		}

		// ── 「文本效果」节名 ────────────────────────────────────────────────
		// 本工程源码是 UTF-8，而游戏 INI 是 ANSI/GBK；直接写中文字面量会被编成
		// UTF-8 字节、与 INI 里的 GBK 字节对不上。故中文名用 GBK 转义常量。
		static const char kEffectSecAscii[] = "TextEffectDefs";
		// "文本效果" 的 GBK 编码：CE C4 / B1 BE / D0 A7 / B9 FB
		static const char kEffectSecGbk[]   = "\xCE\xC4\xB1\xBE\xD0\xA7\xB9\xFB";
		// 同上，UTF-8 编码（E6 96 87 / E6 9C AC / E6 95 88 / E6 9E 9C）：
		// rules 存成 UTF-8 时（如 MO 的 rulesmo.ini）必须用这一份才匹配得上。
		static const char kEffectSecUtf8[]  = "\xE6\x96\x87\xE6\x9C\xAC\xE6\x95\x88\xE6\x9E\x9C";

		/// <summary>取「文本效果」节名；优先 ASCII 别名，其次 GBK 中文名。都没有 → nullptr。</summary>
		static const char* FindEffectSection(CCINIClass* pINI)
		{
			if (!pINI) return nullptr;
			if (pINI->GetSection(kEffectSecAscii)) return kEffectSecAscii;
			if (pINI->GetSection(kEffectSecGbk))   return kEffectSecGbk;   // ANSI/GBK 存档
			if (pINI->GetSection(kEffectSecUtf8))  return kEffectSecUtf8;  // UTF-8 存档
			return nullptr;
		}

		static void LoadTextEffects()
		{
			if (s_effectsLoaded)
				return;
			s_effectsLoaded = true;

			// 读取顺序：[0]=INI_RA2MD（rules(md/mo).ini），[1]=INI_Rules 兜底。
			// ★ 既有覆盖语义保持不变：后遍历的 ini 覆盖同序号效果，避免破坏现网配置。
			CCINIClass* inis[2] = {
				&CCINIClass::INI_RA2MD,
				(CCINIClass::INI_Rules ? CCINIClass::INI_Rules : &CCINIClass::INI_RA2MD) };

			bool newSecSeen = false;
			bool newGlobalComein = false; // 「文本效果」节已显式给出全局出场 → 后续旧路径不再覆盖

			for (int i = 0; i < 2; ++i)
			{
				CCINIClass* pINI = inis[i];
				if (!pINI)
					continue;

				// ── 路径 A（原有，完全兼容）：[TextEffects] 全局出场 + 序号注册表 ──
				if (!newGlobalComein)
				{
					char comeinBuf[24] = { 0 };
					pINI->ReadString("TextEffects", "TextComein", "None", comeinBuf, sizeof(comeinBuf));
					CleanToken(comeinBuf);
					s_globalComein = ParseTextComein(comeinBuf);
				}

				if (pINI->GetSection("TextEffects"))
				{
					const int n = pINI->GetKeyCount("TextEffects");
					for (int k = 0; k < n; ++k)
					{
						const char* key = pINI->GetKeyName("TextEffects", k);
						char name[64] = { 0 };
						if (!key || pINI->ReadString("TextEffects", key, "", name, sizeof(name)) <= 0 || !name[0])
							continue;

						CleanToken(name); // `1=RedCOD ; 说明` → `RedCOD`
						if (!name[0])
							continue;

						// ★ 注册序号从 1 开始；0（或负/非数字）= 不使用，跳过不注册
						const int keyNum = atoi(key);
						if (keyNum < 1)
							continue;

						TextEffectsType e;
						strncpy(e.Name, name, sizeof(e.Name) - 1);
						FillFromSection(pINI, name, e);
						s_effects[keyNum] = e;
					}
				}

				// ── 路径 B（新增）：「文本效果」节 ────────────────────────────
				//   [TextEffectDefs] 或 GBK 的 [文本效果]
				//   数字键 = 内联定义：序号=效果名[,R,G,B[,TextBlinking[,TextComein]]]
				//   非数字键 = 全局动画参数（TextComein / BlinkPeriod / TTL ...）
				//   同序号覆盖路径 A；未写的字段回落到「同名效果段」。
				const char* sec = FindEffectSection(pINI);
				if (sec)
				{
					newSecSeen = true;

					s_anim.BlinkPeriod     = ReadIntClean(pINI, sec, "BlinkPeriod",     s_anim.BlinkPeriod);
					s_anim.DecodeFrames    = ReadIntClean(pINI, sec, "DecodeFrames",    s_anim.DecodeFrames);
					s_anim.TypeSpeed       = ReadIntClean(pINI, sec, "TypeSpeed",       s_anim.TypeSpeed);
					s_anim.FadeIn          = ReadIntClean(pINI, sec, "FadeIn",          s_anim.FadeIn);
					s_anim.FadeOut         = ReadIntClean(pINI, sec, "FadeOut",         s_anim.FadeOut);
					s_anim.TTL             = ReadIntClean(pINI, sec, "TTL",             s_anim.TTL);
					s_anim.UpDownDrop      = ReadIntClean(pINI, sec, "UpDownDrop",      s_anim.UpDownDrop);
					s_anim.UpDownLine      = ReadIntClean(pINI, sec, "UpDownLine",      s_anim.UpDownLine);
					s_anim.UpDownFadeIn    = ReadIntClean(pINI, sec, "UpDownFadeIn",    s_anim.UpDownFadeIn);
					s_anim.UpDownOutFrames = ReadIntClean(pINI, sec, "UpDownOutFrames", s_anim.UpDownOutFrames);
					s_anim.LeaveStep       = ReadIntClean(pINI, sec, "LeaveStep",       s_anim.LeaveStep);
					s_anim.LineHeight      = ReadIntClean(pINI, sec, "LineHeight",      s_anim.LineHeight);

					char nb[24] = { 0 };
					if (pINI->ReadString(sec, "TextComein", "", nb, sizeof(nb)) > 0 && nb[0])
					{
						CleanToken(nb);
						s_globalComein = ParseTextComein(nb);
						newGlobalComein = true;
					}

					const int n2 = pINI->GetKeyCount(sec);
					for (int k = 0; k < n2; ++k)
					{
						const char* key = pINI->GetKeyName(sec, k);
						if (!key || !key[0])
							continue;

						const int keyNum = atoi(key);
						if (keyNum < 1) // 非数字键 = 全局参数，上面已单独读取
							continue;

						char val[192] = { 0 };
						if (pINI->ReadString(sec, key, "", val, sizeof(val)) <= 0 || !val[0])
							continue;

						char seg[6][64];
						int nSeg = 0;
						SplitComma(val, seg, nSeg, 6);
						if (nSeg < 1 || !seg[0][0])
							continue;

						TextEffectsType e;
						strncpy(e.Name, seg[0], sizeof(e.Name) - 1);
						FillFromSection(pINI, seg[0], e); // 先以同名效果段为基线

						if (nSeg >= 4 && seg[1][0]) // 内联 RGB：三段齐全才认，避免空段被当成 0,0,0
						{
							e.R = ClampByte(atoi(seg[1]));
							e.G = ClampByte(atoi(seg[2]));
							e.B = ClampByte(atoi(seg[3]));
						}
						if (nSeg >= 5 && seg[4][0]) // 内联 TextBlinking
							e.Blinking = ParseBoolStr(seg[4]);
						if (nSeg >= 6 && seg[5][0]) // 内联 TextComein
							e.Comein = ParseTextComein(seg[5]);

						s_effects[keyNum] = e;
					}
				}
			}

			SanitizeAnim();

			FS_LOG("[FallingStars] ColoredSubtitle: 效果 %zu 个（序号从 1 起，0=不使用）；"
				"全局 TextComein=%d；「文本效果」节=%s\n",
				s_effects.size(), s_globalComein, newSecSeen ? "已读取" : "未使用");
			FS_LOG("[FallingStars] ColoredSubtitle: 动画 Blink=%d Decode=%d Type=%d FadeIn=%d FadeOut=%d "
				"TTL=%d UpDrop=%d UpLine=%d UpFadeIn=%d UpOut=%d LeaveStep=%d LineH=%d\n",
				s_anim.BlinkPeriod, s_anim.DecodeFrames, s_anim.TypeSpeed, s_anim.FadeIn, s_anim.FadeOut,
				s_anim.TTL, s_anim.UpDownDrop, s_anim.UpDownLine, s_anim.UpDownFadeIn,
				s_anim.UpDownOutFrames, s_anim.LeaveStep, s_anim.LineHeight);
			for (const auto& kv : s_effects)
			{
				const TextEffectsType& e = kv.second;
				FS_LOG("   [%d] %-16s RGB=%d,%d,%d Blink=%s Comein=%d\n", kv.first,
					e.Name, e.R, e.G, e.B, e.Blinking ? "yes" : "no", e.Comein);
			}
		}

		void ClearAll()
		{
			Entries.clear();
			FS_LOG("[FallingStars] ColoredSubtitle: 清空全部字幕\n");
		}

	// ===================================================================
	// TextComein=Random：暗区突围式"故障解码"——乱码池混合字母/数字/符号/汉字，
	// 按字宽分流（半宽/全宽）避免乱码时跳版；每帧一换，0.5s 后解码显现。
	// ===================================================================
	// 半宽故障池（ASCII 字母+数字+符号）
	static const wchar_t* kGlitchHalf =
		L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
		L"#@$%&*+=<>/\\|~^!?.:;";
	// 全宽故障池（常用汉字 + 全角符号）
	static const wchar_t* kGlitchFull =
		L"的一是不了人我在有他这为之大来以个中上们到说国和地也子时道出"
		L"而要于就下得可你年生自会那后能对着事其里所去行过家十用发天如"
		L"然作方成者多日都三小军二无同么经法当长面问政明力现十点争很永"
		L"※◎◇◆■□▲△★☆§±×÷≈≠∈∑√∞";
	// ★ 解码总帧数 / 闪烁周期已收进 AnimCfg（可由「文本效果」节配置），默认 30 / 24。

		// ★ 见上：kBlinkPeriod → s_anim.BlinkPeriod（默认 24）。

		/// <summary>确定性哈希：同一 (seed,gi,group) 稳定，跨帧/跨字不同。</summary>
		static inline unsigned int ScrambleHash(unsigned int a, unsigned int b, unsigned int c)
		{
			unsigned int h = a * 374761393u + b * 668265263u + c * 2246822519u;
			h = (h ^ (h >> 13)) * 1274126177u;
			return h ^ (h >> 16);
		}

	/// <summary>AB 式故障字符：未到本字符解码时间 → 按字宽从半角/全角故障池随机取；到时返回真实字符。空白不乱。
	/// 从左到右依次解码：第 gi 个字符（共 total 个）在 (kDecodeFrames*(gi+1)/total) 帧时显现。</summary>
	static wchar_t ScrambleChar(wchar_t real, unsigned int seed, int gi, int total, int age)
	{
		const int deadline = (total > 0) ? (s_anim.DecodeFrames * (gi + 1)) / total : 0;
		if (age >= deadline) return real;                       // 已解码（从左到右依次显现）
		if (real == L' ' || real == L'\t' || real == 0x3000)     // 空白保持
			return real;
		const bool full = real >= 0x2E80;                        // 全角（CJK/全角符号）
		const wchar_t* pool = full ? kGlitchFull : kGlitchHalf;
		const int n = (int)wcslen(pool);
		return pool[ScrambleHash(seed, (unsigned)gi, (unsigned)age) % n]; // interval=1 → 每帧一换
	}

		static unsigned int s_seedCounter = 0x1234567u;

		void HandleAction(TActionClass* pAction)
		{
			if (!pAction)
				return;

			LoadTextEffects();

		FS_LOG("[FallingStars] ColoredSubtitle: 收到动作 kind=%d 文本=[%s] "
			"效果 ()=%d [] =%d <> =%d\n",
			static_cast<int>(pAction->ActionKind), pAction->Text,
			static_cast<int>(pAction->Param3),
			static_cast<int>(pAction->Param4),
			static_cast<int>(pAction->Param5));

		Entry entry;
		strncpy(entry.Text, pAction->Text, sizeof(entry.Text) - 1);
		entry.Text[sizeof(entry.Text) - 1] = '\0';

		// ── 526 的三个数值参数 → 三种括号各自的效果 ──────────────────────
		// 依据 ModEnc [Actions]（每条动作 7 个参数位）与 YRpp TActionClass：
		//   A1P1 = 模式位（LoadFromINI@0x6DD602 的 `cmp ebx,0xb` 跳转表占用，hook 强制 4）
		//   A1P2 = Text@0x6D（CSF 字幕文本）
		//   A1P3 = Param3@0x34 → 参数1 → () 内文字
		//   A1P4 = Param4@0x38 → 参数2 → [] 内文字
		//   A1P5 = Param5@0x3C → 参数3 → <> 内文字
		const int effectId[3] = {
			static_cast<int>(pAction->Param3),   // 参数1 → ()
			static_cast<int>(pAction->Param4),   // 参数2 → []
			static_cast<int>(pAction->Param5) }; // 参数3 → <>
		BracketEffect* groups[3] = { &entry.Paren, &entry.Square, &entry.Angle };

		for (int i = 0; i < 3; ++i)
		{
			// 序号必须从 1 起；0 / 负数 / 未注册 → Enabled=false → 该括号固定纯白
			if (effectId[i] < 1)
				continue;
			auto itEff = s_effects.find(effectId[i]);
			if (itEff == s_effects.end())
				continue;

			BracketEffect* g = groups[i];
			g->Enabled  = true;
			g->Blinking = itEff->second.Blinking;
			g->R = itEff->second.R; g->G = itEff->second.G; g->B = itEff->second.B;
			// 每种括号用自己的基准色生成自己的 7 色渐变表
			BuildBlinkPalette(g->R, g->G, g->B, g->BlinkR, g->BlinkG, g->BlinkB);
		}

		// ── 出入场：默认用 [TextEffects] 段的【全局】TextComein 兜底；
		//   若三个参数里有任一【带出场方式】的效果，则改用该效果的 TextComein
		//   （() → [] → <> 优先级，取第一个非 None 的）。出场方式对整条 CSF 生效（不论括号），
		//   且效果可只写 TextComein 不写 RGB（如"单纯COD""单纯乱码"）。
		entry.Comein = s_globalComein;
		for (int i = 0; i < 3; ++i)
		{
			if (effectId[i] < 1) continue;
			auto itEff = s_effects.find(effectId[i]);
			if (itEff != s_effects.end() && itEff->second.Comein != Comein_None)
			{
				entry.Comein = itEff->second.Comein;
				break;
			}
		}

			// 显示时长：①「文本效果」节的 TTL 显式给定 → 直接采用（已 clamp 到 1..36000）；
			// ② 否则沿用引擎公式 TTL=[RulesClass+0x14C0]×900 并 clamp 到 [1 秒, 5 秒]，
			//   异常回退 300 帧（旧行为，保持不变）。
			entry.TTL = 300;
			if (s_anim.TTL > 0)
			{
				entry.TTL = s_anim.TTL;
			}
			else if (RulesClass::Instance)
			{
				const double msgDur = *(const double*)(
					reinterpret_cast<const char*>(RulesClass::Instance) + 0x14C0);
				if (msgDur > 0.0)
				{
					int t = static_cast<int>(msgDur * 900.0);
					if (t < 60)  t = 60;
					if (t > 300) t = 300;
					entry.TTL = t;
				}
			}
		entry.MaxTTL = entry.TTL;
		entry.Age = 0;
		entry.Reveal = 0;
		entry.TypeTimer = 0;
		// 下移式 UpToDown：ComeinY=-1 表示待初始化（首帧在 RenderAll 里从目标【上方】起步）；
		// Fade=0 表示从全透明淡入。（其余 Comein 不用这两个字段。）
		entry.ComeinY = (entry.Comein == Comein_UpToDown) ? -1 : 0;
		entry.Fade    = (entry.Comein == Comein_UpToDown) ? 0 : 100;
		entry.Leaving = false;
		entry.LeaveOffset = 0;
		entry.Seed = (s_seedCounter = s_seedCounter * 1103515245u + 12345u);

		// ★ 下移式轮播：新字幕登记时，把【已在场的所有】字幕（不论自身是否为 COD）
		//   全部标记为"让位离场"——它们会从当前位置下移一个行位并同步渐隐，给新字幕腾位置。
		//   （即便上一条本身不是 COD 出场，也要被 COD 新字幕顶下去，满足"让位一个字幕位置"。）
		if (entry.Comein == Comein_UpToDown)
		{
			for (auto& ex : Entries)
				if (!ex.Leaving)
					ex.Leaving = true;
		}

		Entries.push_back(entry);

			// 播放与触发结果 11 相同的提示音 [RulesClass+0x6AC]=IncomingMessage
			if (RulesClass::Instance)
			{
				const int snd = *(const int*)(
					reinterpret_cast<const char*>(RulesClass::Instance) + 0x6AC);
				VocClass::PlayGlobal(snd, 0x2000, 1.0f);
				FS_LOG("[FallingStars] ColoredSubtitle: 播放提示音 snd=%d\n", snd);
			}
		}

		// ===================================================================
		// ★ 居中显示配置：键名与 Phobos 一致，段名 [FallingStars]
		//   MessageDisplayInCenter / .BoardOpacity / .LabelsCount / .RecordsCount
		//   读取顺序：RA2MD.INI → rules（rulesmo.ini / rulesmd.ini），先命中者生效。
		// ===================================================================
		struct CenterCfg
		{
			bool Enabled = false;
			int  BoardOpacity = 40;
			int  LabelsCount = 6;
			int  RecordsCount = 12;
			bool HoverState = false;
		};
		static CenterCfg s_centerCfg;
		static bool      s_centerLoaded = false;

		static const CenterCfg& CenterConfig()
		{
			if (s_centerLoaded)
				return s_centerCfg;
			s_centerLoaded = true;

			CCINIClass* inis[2] = { &CCINIClass::INI_RA2MD,
				(CCINIClass::INI_Rules ? CCINIClass::INI_Rules : &CCINIClass::INI_RA2MD) };

			for (int i = 0; i < 2; ++i)
			{
				char buf[64] = { 0 };
				if (inis[i]->ReadString("FallingStars", "MessageDisplayInCenter", "",
					buf, sizeof(buf)) <= 0 || !buf[0])
					continue;

				s_centerCfg.Enabled = !(_stricmp(buf, "no") == 0
					|| _stricmp(buf, "false") == 0
					|| _stricmp(buf, "0") == 0);
				s_centerCfg.BoardOpacity = inis[i]->ReadInteger(
					"FallingStars", "MessageDisplayInCenter.BoardOpacity", 40);
				s_centerCfg.LabelsCount = inis[i]->ReadInteger(
					"FallingStars", "MessageDisplayInCenter.LabelsCount", 6);
				s_centerCfg.RecordsCount = inis[i]->ReadInteger(
					"FallingStars", "MessageDisplayInCenter.RecordsCount", 12);
				s_centerCfg.HoverState = inis[i]->ReadBool(
					"FallingStars", "MessageApplyHoverState", false);
				break;
			}

			if (s_centerCfg.BoardOpacity < 0)   s_centerCfg.BoardOpacity = 0;
			if (s_centerCfg.BoardOpacity > 100) s_centerCfg.BoardOpacity = 100;
			if (s_centerCfg.LabelsCount < 1)    s_centerCfg.LabelsCount = 1;
			if (s_centerCfg.RecordsCount < 4)   s_centerCfg.RecordsCount = 4;

			FS_LOG("[FallingStars] ColoredSubtitle: 居中配置 MessageDisplayInCenter=%s "
				"BoardOpacity=%d LabelsCount=%d RecordsCount=%d\n",
				s_centerCfg.Enabled ? "true" : "false", s_centerCfg.BoardOpacity,
				s_centerCfg.LabelsCount, s_centerCfg.RecordsCount);
			return s_centerCfg;
		}

		// 段颜色种类：-1=默认(基准色)，-2=()，-3=<>，-4=[]
		enum : int
		{
			kSegDefault = -1,
			kSegParen   = -2,
			kSegAngle   = -3,
			kSegBracket = -4,
		};

		/// <summary>取某段颜色：
		///   未括起 → 固定纯白（永不着色）；
		///   括号   → 用【该括号自己的参数】所选效果的着色：
		///            参数为 0/未注册 → 固定纯白，且不参与任何局部或全局着色；
		///            TextBlinking=no  → 用该效果的 TextColourRGB 本色；
		///            TextBlinking=yes → 在该效果自己的 7 色表上平滑循环渐变。</summary>
		static inline void SegColor(const Entry& e, int kind,
			unsigned char& r, unsigned char& g, unsigned char& b)
		{
			if (kind == kSegDefault)
			{
				r = 255; g = 255; b = 255; // 未括起文字固定纯白
				return;
			}
			// 括号种类 → 对应参数组（参数1=() / 参数2=[] / 参数3=<>）
			const BracketEffect* pe = nullptr;
			switch (kind)
			{
			case kSegParen:   pe = &e.Paren;  break;
			case kSegBracket: pe = &e.Square; break;
			case kSegAngle:   pe = &e.Angle;  break;
			default: break;
			}
			// 该括号的参数为 0 / 未注册 → 纯白，且彻底退出（不受其它括号的效果影响）
			if (!pe || !pe->Enabled)
			{
				r = 255; g = 255; b = 255;
				return;
			}
			if (pe->Blinking)
			{
				// 平滑渐变：在该效果自己的 7 个派生色之间【连续插值】循环（不硬跳）
				float pos = fmodf((float)e.Age / (float)s_anim.BlinkPeriod, 7.0f);
				if (pos < 0.0f) pos += 7.0f;
				const int i0 = (int)pos;
				const float f = pos - (float)i0;
				const int i1 = (i0 + 1) % 7;
				r = (unsigned char)(pe->BlinkR[i0] * (1.0f - f) + pe->BlinkR[i1] * f + 0.5f);
				g = (unsigned char)(pe->BlinkG[i0] * (1.0f - f) + pe->BlinkG[i1] * f + 0.5f);
				b = (unsigned char)(pe->BlinkB[i0] * (1.0f - f) + pe->BlinkB[i1] * f + 0.5f);
				return;
			}
			// TextBlinking=no：直接用该效果的 TextColourRGB 本色
			r = pe->R; g = pe->G; b = pe->B;
		}

		// ===================================================================
		// 渲染：左上角 / 居中列，黑底 + 逐段彩色文字 + 打字机 / 出入场动画
		// ===================================================================
		void RenderAll()
		{
			if (Entries.empty())
				return;

			DSurface* pSurface = DSurface::Composite;
			if (!pSurface)
				return;
			const int screenW = pSurface->GetWidth();
			const int screenH = pSurface->GetHeight();
			if (screenW <= 0 || screenH <= 0)
				return;

			const int lineHeight = s_anim.LineHeight;
			const CenterCfg& cfgC = CenterConfig();
			const bool s_bCenter = cfgC.Enabled;
			const int kMaxStack = s_bCenter ? cfgC.LabelsCount : 5;

		// 下移式 UpToDown：入场从锚点【上方】下移落位；被新字幕顶替后
		// 【下移一个字幕行位】并同步【渐隐】消失（不是一直滑到屏幕外）。
		const int upAnchorY = screenH - screenH / 5 - 18; // 固定显示槽位（字幕落到这里）
		// 以下五项由「文本效果」节覆盖；默认值即旧版硬编码（18/18/10/8/3）。
		const int kDownDrop      = s_anim.UpDownDrop;      // 入场起点：锚点【上方】像素
		const int kDownLine      = s_anim.UpDownLine;      // 离场下移总距离：一个字幕行位
		const int kDownFadeIn    = s_anim.UpDownFadeIn;    // 入场淡入帧数
		const int kDownOutFrames = s_anim.UpDownOutFrames; // 离场帧数（与 dy/3 同步）
		const int kLeaveStep     = s_anim.LeaveStep;       // 非COD 离场每帧下移像素

		// 第一趟：Age++ + 下移式 UpToDown 动画 + TTL 递减 + 超时移除
		for (auto it = Entries.begin(); it != Entries.end();)
		{
			++it->Age;

			// ── 离场（让位）：已被新字幕顶替 → 下移一个行位 + 同步渐隐 ──
			// COD 与非COD 共用：无论自身出场方式，被 COD 新字幕顶到时都"让位一个字幕位置"。
			if (it->Leaving)
			{
				it->Fade -= 100 / kDownOutFrames;
				if (it->Comein == Comein_UpToDown)
				{
					// COD：绝对 Y 从锚点再下移一个行位（dy/3 指数逼近，与入场同手感）
					const int targetY = upAnchorY + kDownLine;
					const int dy = targetY - it->ComeinY;
					if (dy > 0)
					{
						int step = dy / 3;
						if (step == 0) step = 1;
						it->ComeinY += step;
					}
				}
				else
				{
					// 非COD：相对下移一个字幕行位（每帧 kLeaveStep，8 帧走完约一行）
					it->LeaveOffset += kLeaveStep;
				}
				if (it->Fade <= 0)               // 淡尽 → 移除
				{
					it = Entries.erase(it);
					continue;
				}
			}
			// ── 入场（仅 COD）：从锚点【上方】下移落位 + 淡入 ──
			else if (it->Comein == Comein_UpToDown)
			{
				if (it->ComeinY < 0)                 // 首帧：从锚点【上方】起步
					it->ComeinY = upAnchorY - kDownDrop;

				// 入场：Y 平滑【下移】逼近锚点槽位（从上往下落，减速到位）
				const int dy = upAnchorY - it->ComeinY;
				if (dy > 0)
				{
					int step = dy / 3;
					if (step == 0) step = 1;
					it->ComeinY += step;
				}
				if (it->Fade < 100)              // 淡入
				{
					it->Fade += 100 / kDownFadeIn;
					if (it->Fade > 100) it->Fade = 100;
				}
			}

			// 正在离场（渐隐中）的字幕不按 TTL 移除，让它走完渐隐动画
			if (it->Leaving)
				++it;
			else if (--it->TTL <= 0)
				it = Entries.erase(it);
			else
				++it;
		}
			while (static_cast<int>(Entries.size()) > kMaxStack)
				Entries.erase(Entries.begin());
			while (static_cast<int>(Entries.size()) > cfgC.RecordsCount)
				Entries.erase(Entries.begin());

			// 第二趟：绘制
			const int nEntries = static_cast<int>(Entries.size());
			int idx = 0;
			for (auto it = Entries.begin(); it != Entries.end(); ++it, ++idx)
			{
				const int order = nEntries - 1 - idx; // 0 = 最新

				// 1) CSF 解析 → 宽字符（先 LoadString 再解析括号分组）
				if (!it->Text[0])
					continue;
				wchar_t wtext[0x100] = { 0 };
				const wchar_t* pResolved = StringTable::LoadString(it->Text);
				std::wstring resolved;
				if (pResolved && pResolved[0])
				{
					resolved = pResolved;
				}
				else
				{
					wchar_t literal[0x100] = { 0 };
					MultiByteToWideChar(CP_ACP, 0, it->Text, -1,
						literal, static_cast<int>(sizeof(literal) / sizeof(wchar_t)) - 1);
					resolved = literal;
				}
				const std::wstring expanded = FS::CsfText::ExpandSingleLine(resolved.c_str());
				wcsncpy(wtext, expanded.c_str(), sizeof(wtext) / sizeof(wchar_t) - 1);
				const size_t fullLen = wcslen(wtext);

				// 2) 打字机（None/Fading/UpToDown 用；Random 用乱码揭示，见下）
				const int kTypeSpeed = s_anim.TypeSpeed;
				if (it->Comein != Comein_Random)
				{
					if (++it->TypeTimer >= kTypeSpeed)
					{
						it->TypeTimer = 0;
						if (it->Reveal < static_cast<int>(fullLen))
						{
							++it->Reveal;
							if (RulesClass::Instance)
							{
								const int bleep = *(const int*)(
									reinterpret_cast<const char*>(RulesClass::Instance) + 0x6C4);
								VocClass::PlayGlobal(bleep, 0x2000, 1.0f);
							}
						}
					}
				}

				// 3) 解析三种括号分段（基于完整文本；括号永不绘制）
				struct Seg { const wchar_t* p; int len; int colorKind; };
				Seg segs[32];
				int nSegs = 0;

				const wchar_t* p = wtext;
				const wchar_t* segStart = wtext;
				while (*p && nSegs < 31)
				{
					int kind = 0;
					const wchar_t* close = nullptr;
					const wchar_t openCh = p[0];
					if (openCh == L'(' || openCh == L'（')
					{
						close = wcschr(p + 1, (openCh == L'(') ? L')' : L'）');
						if (close) kind = kSegParen;
					}
					else if (openCh == L'<' || openCh == L'《')
					{
						close = wcschr(p + 1, (openCh == L'<') ? L'>' : L'》');
						if (close) kind = kSegAngle;
					}
					else if (openCh == L'[' || openCh == L'【')
					{
						close = wcschr(p + 1, (openCh == L'[') ? L']' : L'】');
						if (close) kind = kSegBracket;
					}

					if (close)
					{
						if (p > segStart)
							segs[nSegs++] = { segStart, static_cast<int>(p - segStart), kSegDefault };
						if (close > p + 1)
							segs[nSegs++] = { p + 1, static_cast<int>(close - p - 1), kind };
						p = close + 1;
						segStart = p;
						continue;
					}
					++p;
				}
				if (p > segStart)
					segs[nSegs++] = { segStart, static_cast<int>(p - segStart), kSegDefault };

				// 3b) 黑底完整宽度 = 各段完整长度宽度之和
				int totalW = 0;
				RectangleStruct dimFull = Drawing::GetTextDimensions(wtext, { 0, 0 }, 0, 0, 0);
				for (int i = 0; i < nSegs; ++i)
				{
					wchar_t tmp[0x100] = { 0 };
					wcsncpy(tmp, segs[i].p, segs[i].len);
					RectangleStruct dim = Drawing::GetTextDimensions(tmp, { 0, 0 }, 0, 0, 0);
					totalW += dim.Width;
				}

			// 4) 淡入淡出因子：
			//    Fading   = 渐隐渐显（前 kFadeIn 淡入、后 kFadeOut 淡出）；
			//    UpToDown = 下移式（用 Entry.Fade 做入场淡入；离场靠下移出屏，不淡出）。
			float fade = 1.0f;
			if (it->Comein == Comein_Fading)
			{
				const int fin = s_anim.FadeIn, fout = s_anim.FadeOut;
				const int age = it->Age;
				if (age < fin)
					fade = SmoothStep(static_cast<float>(age) / fin);
				else if (age > it->MaxTTL - fout)
					fade = SmoothStep(static_cast<float>(it->MaxTTL - age) / fout);
			}
			else if (it->Comein == Comein_UpToDown)
			{
				fade = it->Fade / 100.0f;
			}
			else if (it->Leaving)
			{
				fade = it->Fade / 100.0f; // 非COD 让位离场：同样跟随透明度渐隐
			}

			// 5) 布局
			int posX, posY;
			if (it->Comein == Comein_UpToDown)
			{
				posX = (screenW - totalW) / 2;   // 下移式：水平居中
				posY = it->ComeinY;
			}
			else if (s_bCenter)
			{
				const int kPhobosLine = 18;
				const int sideW = screenW / 6;
				posX = sideW + 14;
				posY = (screenH - screenH / 8) - (order + 1) * kPhobosLine - 14;
				if (posY < 0) posY = 0;
			}
			else
			{
				posX = 8;
				posY = 8 + idx * lineHeight;
				if (posY > screenH - 24) posY = screenH - 24;
			}
			// 非COD 让位离场：在自身布局基础上再下移一个行位（与渐隐同步）
			if (it->Leaving && it->Comein != Comein_UpToDown)
				posY += it->LeaveOffset;

			// 6) 黑底（Fading / UpToDown 用半透明黑底并随 fade 变淡；居中用 BoardOpacity）
			RectangleStruct bg = { posX - 4, posY - 2, totalW + 8,
				s_bCenter ? 18 : (dimFull.Height + 4) };
			ColorStruct dark { 0, 0, 0 };
			if (it->Comein == Comein_Fading || it->Comein == Comein_UpToDown || s_bCenter)
			{
				int op = s_bCenter ? cfgC.BoardOpacity : 100;
				op = static_cast<int>(op * fade + 0.5f);
				if (op > 0)
					pSurface->FillRectTrans(&bg, &dark, op);
			}
			else
			{
				pSurface->FillRect(&bg, COLOR_BLACK);
			}

				// 7) 逐段绘制
				int x = posX;
				for (int i = 0; i < nSegs; ++i)
				{
					const Seg& sg = segs[i];
					const int segOff = static_cast<int>(sg.p - wtext);

					// 段颜色
					unsigned char cr, cg, cb;
					SegColor(*it, sg.colorKind, cr, cg, cb);
					if (fade < 1.0f)
					{
						cr = ClampByte(static_cast<int>(cr * fade + 0.5f));
						cg = ClampByte(static_cast<int>(cg * fade + 0.5f));
						cb = ClampByte(static_cast<int>(cb * fade + 0.5f));
					}
					const COLORREF color = Rgb565(cr, cg, cb);

				if (it->Comein == Comein_Random)
				{
					// Random：从左到右依次解码——每位在 (kDecodeFrames*(全局序+1)/总长) 帧时显现，
					// 之前按字宽从故障池随机乱码；整段始终占位（测宽用真实文本）。
					wchar_t disp[0x100] = { 0 };
					const int totalLen = static_cast<int>(fullLen);
					for (int c = 0; c < sg.len && c < 0xFF; ++c)
						disp[c] = ScrambleChar(sg.p[c], it->Seed, segOff + c, totalLen, it->Age);
					// 用真实文本测宽（乱码与真实同位同宽）
						wchar_t realtmp[0x100] = { 0 };
						wcsncpy(realtmp, sg.p, sg.len);
						RectangleStruct dim = Drawing::GetTextDimensions(realtmp, { 0, 0 }, 0, 0, 0);
						pSurface->DrawText(disp, x, posY, color);
						x += dim.Width;
					}
					else
					{
						// 打字机：按 Reveal 裁剪可见部分
						int vis = it->Reveal - segOff;
						if (vis <= 0)
							continue;
						if (vis > sg.len)
							vis = sg.len;
						wchar_t tmp[0x100] = { 0 };
						wcsncpy(tmp, sg.p, vis);
						RectangleStruct dim = Drawing::GetTextDimensions(tmp, { 0, 0 }, 0, 0, 0);
						pSurface->DrawText(tmp, x, posY, color);
						x += dim.Width;
					}
				}
			}
		}
	}
} // namespace FS

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class ColoredSubtitleModule final : public FS::IModule
{
public:
	static ColoredSubtitleModule& Instance()
	{
		static ColoredSubtitleModule instance;
		return instance;
	}

	const char* Name() const override { return "ColoredSubtitle"; }

	void OnScenarioClear() override
	{
		FS::ColoredSubtitle::ClearAll();
	}
};

REGISTER_MODULE(ColoredSubtitleModule)

