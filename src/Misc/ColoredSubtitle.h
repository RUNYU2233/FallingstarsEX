#pragma once

#include <YRpp.h>
#include <vector>

namespace FS
{

	// ===========================================================================
	// 触发结果 526「彩色字幕 / 字幕效果事件」— FallingStars 自定义触发动作
	//
	// ★ 0.2 起从"引擎内置 43 色编号"升级为【字幕效果事件】系统：
	//   颜色、括号渐变、出入场动画全部改由 rulesmd.ini 的 [TextEffects]
	//   注册表驱动（红警 INI 注册表风格），不再用引擎 [Colors] 颜色编号。
	//
	// ── [TextEffects] 注册表（写在 rulesmd.ini，RA2 注册表风格）────────────
	//   [TextEffects]                 ; 注册表：序号 = 效果名（★ 序号从 1 开始）
	//   1=Default
	//   2=Alert
	//   3=Info
	//
//   [Default]                     ; 每个效果名一段配置
//   TextColourRGB=255,255,255     ; 该效果的基准色（作用于【引用它的那种括号】字段）
//   TextBlinking=no               ; 该效果的括号字段是否做 7 色平滑渐变
//   TextComein=None               ; 该效果的出入场：None/Fading/UpToDown/Random
//   ...
//
// ── 动作 526 的参数布局（权威依据：ModEnc [Actions] + YRpp TActionClass）──
//   地图 [Actions] 行：ID=NUM,526, A1P1, A1P2, A1P3, A1P4, A1P5
//            （Mode）   │      │      │     │     └─ 参数3 → <> 内文字的效果序号 Param5@0x3C
//                       │      │      │     └─────── 参数2 → [] 内文字的效果序号 Param4@0x38
//                       │      │      └───────────── 参数1 → () 内文字的效果序号 Param3@0x34
//                       │      └──────────────────── CSF 字幕文本（Text@0x6D，≤31 字节）
//                       └─────────────────────────── 模式位：被引擎 LoadFromINI 占用
//                                                    （hook 强制 4），不承载数据，留空即可
//   ★ 为什么是 A1P3/P4/P5：A1P1 被引擎当【模式位】吃掉（0x6DD602 `cmp ebx,0xb`
//     + `jmp [ebx*4+0x6DD880]` 跳转表），必须是 4 才能让 A1P2 落进 Text@0x6D；
//     所以真正自由的数据位只有 A1P3/A1P4/A1P5，正好对应 () / [] / <> 三种括号。
//
//   ★ 三个参数都填 [TextEffects] 注册序号（1..N），【只控制颜色】：填 0（或留空）
//     = 该种括号不染色（固定纯白），且不受其它括号效果影响。
//   ★ 出场方式 TextComein 双层：
//     ① 每【个效果】可自带 TextComein（写在该效果的 [段] 里，如 [RedCOD] 段内 TextComein=UpToDown）；
//        不写=无，则该效果只管颜色。这样"红色COD式""单纯COD""单纯乱码"等组合可各自独立注册。
//     ② [TextEffects] 段还能写一个【全局】TextComein 作兜底（不写=无效果）；当三个参数都没
//        指定出场方式时，整条字幕用全局值。对整条 CSF（所有文字，不论括号）生效；
//        与颜色/括号解耦，想用"全局出现方式"时无需定义任何 RGB 颜色值。
//
// ── 文本语法（三种括号标记）──────────────────────────────────────────
//   (文字) / （文字）  → 用【参数1】选的效果着色
//   [文字] / 【文字】  → 用【参数2】选的效果着色
//   <文字> / 《文字》  → 用【参数3】选的效果着色
//   其余未括起 → 固定纯白。括号本身永不绘制。
//   效果 TextBlinking=no  → 该括号用其 TextColourRGB 本色的基准色；
//                  =yes → 在该效果的 7 色调色板间循环平滑渐变（相邻色插值，不硬跳）。
	//
	// ── TextComein 出入场（可写在【每个效果的段】里，也可写在 [TextEffects] 段作全局兜底；
	//    对整条字幕所有文字生效，不论括号）──
	//   None     ：原样（打字机逐字 + 堆叠）。
	//   Fading   ：渐隐渐显（整条淡入淡出：文字亮度 + 黑底透明度同步）。
	//   UpToDown ：底部居中 + 【下移式轮播】：
	//             入场：新字幕从锚点【上方】18px 处向下移动落位（同时淡入）；
	//             退场：出现第二条字幕（不论它本身是否为 COD）时，上一条【让位】——
	//             在 kDownOutFrames(8) 帧内下移一个字幕行位并同步渐隐（滑到哪淡到哪、滑满即淡尽）；
	//             文字亮度与【黑色半透明背景】都跟随该透明度一起渐隐。
	//             ★ 即"使用 COD 出场时，会让上一句（无论它本身用不用 COD）下移让位一个字幕位置"。
	//   Random   ：暗区突围式"故障解码"——每位按字宽从混合故障池(字母/数字/符号/汉字)
	//             随机不断变换，【从左到右依次解码】显现为 CSF 文本（整条约 0.5s 扫完）。
	//
	// 音效（与触发结果 11 一致，运行时动态解析，全 mod 通用）：
	//   登记提示音 [RulesClass+0x6AC]=IncomingMessage；打字音 [RulesClass+0x6C4]=MessageCharTyped。
	//
	// 引擎侧 Hook（复用 UnitCounter 的三个共享 Hook）：
	//   0x7265C0 TriggerClass::FireActions       —— 动作分发（526 → 本模块）
	//   0x7275D0 TriggerTypeClass::LoadFromINIList —— 新场景清空
	//   0x4F4583 GScreenClass::Render 内          —— 每帧渲染
	// ===========================================================================
	namespace ColoredSubtitle
	{
		/// <summary>动作类型。</summary>
		enum ActionKind : int
		{
			Action_ColoredSubtitle = 526, // 彩色字幕 / 字幕效果事件
		};

		/// <summary>TextComein 出入场方式。</summary>
		enum ComeinMode : int
		{
			Comein_None = 0,     // 原样
			Comein_Fading = 1,   // 渐隐渐显
			Comein_UpToDown = 2, // 从上浮入到下，旧的被新的顶下屏
			Comein_Random = 3,   // 数字/汉字随机变换后揭示
		};

		/// <summary>一种括号字段所引用的 [TextEffects] 效果。
		/// 由 526 的三个数值参数各自选定：值为 0 / 序号未注册 → Enabled=false →
		/// 该括号内的文字固定纯白，且不参与任何着色（不受其它括号的效果影响）。</summary>
		struct BracketEffect
		{
			bool Enabled = false;               // 对应参数非 0 且已注册 → true
			bool Blinking = false;              // TextBlinking
			unsigned char R = 255, G = 255, B = 255; // TextColourRGB 基准色
			unsigned char BlinkR[7] = { 0 };    // 基准色色相旋转均分 7 色（[0] 最接近基准）
			unsigned char BlinkG[7] = { 0 };
			unsigned char BlinkB[7] = { 0 };
		};

		/// <summary>单条字幕的运行期数据（效果配置在 HandleAction 时一次性解析入库）。</summary>
		struct Entry
		{
			char Text[0x100] = { 0 }; // 字幕文本（可含 ()、<>、[] 标记）
			int TTL = 0;              // 剩余显示帧数（每帧递减，归零消失）
			int MaxTTL = 0;           // 初始 TTL（用于渐隐渐显进度）
			int Age = 0;              // 自创建以来的帧数（渐变/随机变换计时）
			int Reveal = 0;           // 打字机：已揭示字符数
			int TypeTimer = 0;        // 打字机：帧累积

		// —— 三种括号各自引用的【颜色】效果（HandleAction 时按 A1P3/A1P4/A1P5 定稿）——
		BracketEffect Paren;    // () 内文字 ← 参数1（Param3@0x34）
		BracketEffect Square;   // [] 内文字 ← 参数2（Param4@0x38）
		BracketEffect Angle;    // <> 内文字 ← 参数3（Param5@0x3C）
		// 全局出入场：取自 [TextEffects] 段的全局 TextComein（与括号/颜色无关）；
		// 不写 → Comein_None（无动画）。
		int  Comein = Comein_None;
		int  ComeinY = 0;               // UpToDown：当前绘制 Y（-1=待初始化）
		int  Fade = 100;                // UpToDown：透明度 0..100（入场淡入 / 离场渐隐）
		bool Leaving = false;           // 已被新字幕顶替 → 让位：下移一个行位并渐隐（COD 与 非COD 共用）
		int  LeaveOffset = 0;           // 非COD 离场时的下移像素累加（COD 用 ComeinY，不用此字段）
		unsigned int Seed = 0;          // Random：本条目随机种子（区分多条字幕的乱码序列）
		};

		/// <summary>全局登记表（允许叠加多条）。</summary>
		extern std::vector<Entry> Entries;

		/// <summary>新场景开始时清空全部字幕。</summary>
		void ClearAll();

		/// <summary>处理触发动作 526：按 P3 选 [TextEffects] 效果并登记一条字幕。</summary>
		void HandleAction(TActionClass* pAction);

		/// <summary>每帧渲染：效果配置 + 出入场动画 + 括号分色/渐变 + 超时消失。</summary>
		void RenderAll();
	}

} // namespace FS
