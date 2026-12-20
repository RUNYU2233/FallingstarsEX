#pragma once

#include <YRpp.h>

// ===========================================================================
// BattleFlag（战旗 / 所属方占领）—— 无需触发动作，纯 INI 驱动
//
// 需求（2026-09-30 用户确认）：
//   使用该机制的单位，会根据【自身一定范围内的各所属方单位数量】改变自己的所属方：
//     · 范围内某所属方单位数达到 BattleFlagStrength → 启动占领进度条
//     · 范围内存在多个所属方时 → 优先变成【单位数最多】的那个所属方
//     · 有两个及以上所属方【并列最多】→ 进度条停滞（保持当前进度与目标）
//     · 只有一个所属方满足条件时 → 进度条走满 BattleFlagTime 帧后完成占领
//   范围与进度条图像均可指定（范围 = BattleFlagRange，图像 = BattleFlagSHP）。
//
// ---------------------------------------------------------------------------
// INI（写在【类型】小节 —— 单位类型或建筑类型，如 [SOMEFLAG] / [CAEXPS]）
//
//   BattleFlagRange    范围（格，默认 3，clamp 1-10）
//                      以战旗单位所在格为中心，按格距 dx²+dy² ≤ Range² 统计
//   BattleFlagStrength ★ 启用键：范围内的单位数达到该值才启动进度条
//                      （必须 ≥ 1 才启用本机制；不写 = 该单位不启用）
//   BattleFlagTime     占领耗时（帧，60 帧 = 1 秒；默认 120 = 2 秒，clamp 1-36000）
//   BattleFlagSHP      进度条图像（SHP 文件名，可省略 .shp 后缀）
//   BattleFlagPal      绘制进度条 SHP 所用的色盘（.pal 文件名，可省略后缀）
//                      ★ 默认 = `palette`（引擎内置的 FileSystem::PALETTE_PAL）
//   BattleFlagOffset   进度条相对单位底部抬高的像素数（默认 48，clamp 0-400）
//
//   BattleFlagRangeCircle  范围指示圈（超武指示圈）显示时机：
//        0 = 不显示
//        1 = 仅"正在被占领"时显示（进度 > 0）
//        2 = 范围内有任一单位时显示
//        3 = 常显（该载体启用本机制就画）—— 默认
//   BattleFlagCircleColor  范围指示圈颜色（R,G,B）
//        ★ 不写 = 跟随所属方颜色（占领中 = 占领方颜色；否则 = 当前所属方颜色；
//          中立/取不到 → 灰色）
//        写了 = 强制使用该固定颜色（如 255,255,255）
//   BattleFlagCircleView   范围指示圈对谁可见：
//        0 = 所有人可见 —— 默认
//        1 = 仅"占领方及其盟友"可见（只有推进的一方能看见）
//        2 = 仅"本地玩家方（含盟友）在范围内有单位"时可见
//            （＝只有当自己也在这片区域里才看得见）
//
//   BattleFlagFillStyle    进度条填充方式：
//        0 = 不填充（只画底图）
//        1 = 纯色矩形：把已填充区域直接涂成所属方颜色
//            （矩形 = 帧矩形向内缩 BattleFlagFillInset 像素）
//        2 = 按调色板索引重着色 —— 默认，也是推荐用法。
//            把底图里"颜色 == 调色板索引 BattleFlagFillIndex"的像素
//            就地改写成【所属方颜色】，只作用于"已填充"的那一段宽度。
//            → 你的 SHP 用什么形状的填充区都行，只认颜色，不认几何。
//   BattleFlagFillIndex    要重着色的调色板索引（默认 14，clamp 0-255）
//                          —— SHP 里"用来表示填充区"的那个颜色索引
//   BattleFlagFillInset    BattleFlagFillStyle=1 时相对帧矩形的内缩像素（默认 1）
//   BattleFlagBarWhenOwned 建筑已经属于某个所属方（非中立）时，是否把整条填充
//                          显示成该所属方的颜色（默认 yes）
//                          —— 对应"变成指定所属方后该色部分变成所属方颜色"
//
//   BattleFlagCaptureColorFade  占领【非中立归属】的建筑时，进度条填充是否按
//                          【旧色褪去 → 灰色缓冲 → 新色漫上】绘制（默认 yes）：
//                             0% → 45%（BattleFlagCaptureFadePercent）：
//                                  旧所属方的颜色从【右端往左】褪去（露出灰色底条），
//                                  45% 进度时旧色全部褪完；
//                             之后【缓冲期】时长 = BattleFlagCaptureBufferTime（秒，默认 0.1）：
//                                  整条只剩灰底、不画任何填充 —— 避免占领太快时
//                                  "旧色还没褪干净新色就漫上来了"；
//                             缓冲期结束后 → 100%：
//                                  新所属方的颜色从【左端往右】漫上来，到 100% 铺满整条。
//                          no = 保持原行为（整条按进度从左往右增长、直接用占领方颜色）。
//
//   BattleFlagKeepProgress  占领方部队【中途离开范围】时，已涨的进度怎么处理（默认 yes）：
//                              yes = 【停滞】：进度不清零、占领方也不换，进度条停在原处，
//                                    等占领方回来接着涨 —— 中途离开进度条不会变。
//                              no  = 【归零】：进度清零，进度条恢复成原所属方满条。
//                          注：无论开关如何——
//                              "并列最多 / 领先不足" → 【停滞】；
//                              ★【当前所属方重新成为最多方】（它的部队回来了 / 守住了）：
//                                占领进度【清零】，进度条【先退回灰色、再涨回该所属方的颜色】
//                                （这一段进度恒为 0，纯显示动画；涨满即回到"已属某方"显示）。
//                              ★【换人】（另一个所属方成为唯一胜者）：
//                              【只继承"进度条位置"，不继承"占领进度"】——
//                                占领计时归零（新占领方从头计时），而进度条接着原占领方的
//                                位置走：先把原占领方的颜色【退回灰色点】（= 进度条约
//                                CaptureFadePercent 处），再让新占领方的颜色从灰色点
//                                一路涨到满（即条子只走"后半段"）。退回速度 =
//                                BattleFlagRewindRate（倍率，默认 2.0）。
//                              ★ 退回时显示的颜色是【换人前那个占领方】的颜色，
//                                不是建筑当前所属方（挂载载体所属方）的颜色；
//                                只有"首次占领"（原本没有占领方）才用建筑当前所属方颜色。
//
// ★ 范围指示圈不会透过战争迷雾显示：绘制前逐采样点检查
//   `MapClass::IsLocationShrouded / IsLocationFogged`，被迷雾/黑幕遮住的
//   采样点直接跳过（环按可见段分段画）。
//
//   BattleFlagEnemyOnly    占领生效条件（相对【建筑当前所属方】）：
//        yes = 默认。只有"占领方与建筑当前所属方【敌对】"时才触发占领
//              —— 建筑已属于自己或盟友时【不会】被翻过来；
//                中立建筑不属于任何人的盟友 → 任何一方都能占。
//        no  = 不做敌我甄别（任何人只要范围内单位够多就能占领）
//
//   ── 以下 4 个为新增词条（占领规则扩展 + 占领后空投增援）──
//
//   BattleFlagAllensAttack  友方占领许可（默认 no）：
//        no  = 默认。只有"占领方与当前所属方【敌对】"才占领（同 EnemyOnly=yes）。
//        yes = 不论敌友：只要范围内【单位数最多】的那个所属方，其单位数
//              【多于己方（战旗当前所属方）在范围内的单位数】就开始占领
//              —— 也就是盟友也能把战旗"和平接管"过来。
//
//   BattleFlagAmountLimited 领先幅度门限（默认 0 = 不额外要求，clamp 0-1000）：
//        当【存在两个及以上所属方】在范围内时，"最多单位方"必须比
//        "第二多所属方"【多出至少这么多单位】才允许启动/推进占领；
//        达不到 → 视作"归属未明"，进度停滞（同并列最多）。
//        ★ 对 BattleFlagAllensAttack 同样生效（两者叠加判断）。
//
//   BattleFlagReinforcementType  占领完成后的【空投增援单位】ID。支持两种写法：
//        ① "E1"      —— 只写单位注册名，数量取 BattleFlagReinforcementCount
//        ② "12xE1"   —— "数字x单位注册名" 一体现写，数量由前缀直接给出
//                       （前缀数量优先于 BattleFlagReinforcementCount）
//        占领成功（SetOwningHouse）后，在战旗所在位置用引擎原生【空投/降落伞】
//        方式把该单位投下来（ObjectClass::SpawnParachuted，单位挂伞从天而降）。
//        增援归属 = 占领方（新所属方）。
//
//   BattleFlagReinforcement  占领完成后是否【空投增援】（开关，默认 no）：
//        yes = 占领成功后按 BattleFlagReinforcementType 空投该单位。
//        no / 不写 = 不增援。
//        ★ 需同时写 BattleFlagReinforcementType 才有效果；
//          该单位类型找不到时只记一次日志、不影响占领本身。
//
//   BattleFlagReinforcementCount  空投增援的【数量】（默认 1，clamp 1-20）：
//        一次占领成功投出多少个 BattleFlagReinforcementType 单位。
//        ★ 若 ReinforcementType 里已写 "12xE1" 前缀，则以前缀为准。
//        多个单位会【散开】投放在战旗周围（按环形偏移落在相邻格），不会叠在同一点。
//        例：=2 → 占领成功时空投 2 辆天启坦克(APOC)。
//
//   ── 运输机自动投放（按兵种，每超阈值加 1 架）──
//   ── 运输机载运投放（每架载 N 个，飞入后由飞机投下）──
//   判兵种用的是 YR/Phobos 统一的【单位注册表】[InfantryTypes] / [VehicleTypes]
//   （不是单位的 Category 字段 —— 那是模组自定义、命名不统一的）：
//       在 [InfantryTypes] 里 → 步兵；在 [VehicleTypes] 里 → 载具/坦克。
//
//   BattleFlagReinforcePerInfantry  每架运输机载运多少个【步兵】（默认 8）
//   BattleFlagReinforcePerTank      每架运输机载运多少个【坦克/载具】（默认 4）
//       例：一次性投放 20 个步兵 → 20/8 向上取整 = 3 架运输机（分批 8/8/4）；
//           一次性投放 9 个坦克   → 9/4  向上取整 = 3 架运输机。
//       （"每超过 N 个就多一架"取向上取整：1~N 个为 1 架，N+1~2N 为 2 架，依此类推）
//
//   BattleFlagReinforceTransport  运输机类型 ID（可写可不写）：
//       ★ 不写 = 【按占领方阵营自动选】：读该所属方【国家段】的 `ParaDrop.Aircraft`
//         （即 YR/MO 各阵营专属空投机，如 UnitedStates→PDPLANEUS、USSR→PDPLANE2 …），
//         再兜底到 PDPLANE 等通用空投机。
//       ★ 写了 = 固定用你这个机型（覆盖阵营自动选择）。
//       ★ 运输机【从地图边界飞入】，飞抵建筑【旁边】时，把增援单位【一个接一个地】
//         从飞机身上投下（每个单位从飞机当前位置挂伞下落，边飞边投，拖成一串伞兵线），
//         随后继续飞出（对侧）边界消失。不是到点一次性刷一堆。
//         运输机数量 = ceil(增援数量 / 每架载运量)：步兵每 PerInfantry 个 1 架、
//         坦克每 PerTank 个 1 架；每架只投自己那批（如 20 步兵 / 每架 8 → 3 架，分批 8/8/4）。
//         ★ 若运输机类型找不到，则退化为"直接在建筑旁伞降"（保证兵一定到场）。
//         ★ 飞机的投放使用引擎原生空投（SpawnParachuted，任意兵种可用，含载具/坦克，
//           不像原生 ParaDrop 只支持步兵）；飞机用侦察机飞越任务（SpyplaneApproach）自行飞离。
//
//   ── 单位越多占领越快 ──
//   BattleFlagMoreIsGood  是否"单位越多占领越快"（开关，默认 no）：
//        no  = 不变（始终 BattleFlagTime 帧完成，不论范围内多少单位）。
//        yes = 范围内【超出阈值(BattleFlagStrength)的每多 1 个单位】，占领速度提升
//              BattleFlagMoreIsGoodPercent 百分比（越多人占得越快）。
//              例：Strength=5、Percent=5、范围内 9 个单位 → 比阈值多 4 个 →
//                  速度 = 1 + 4×5% = 1.2 倍 → 只需 Time/1.2 帧完成。
//
//   BattleFlagMoreIsGoodPercent  每多 1 个单位提速百分比（默认 5，即 5%）
//
// ★ 进度条渲染 = 底图 + 填充：
//     ① 底图：用 BattleFlagPal 指定的色盘（默认 palette）把 SHP 的【第 0 帧】
//        整条铺满 → 保留你画的边框 / 底纹 / 填充区底色。
//     ② 填充：按 BattleFlagFillStyle 处理"已填充"区域
//        （宽度 = 帧宽 × 进度比例，从左往右增长）。
//     ★ 默认（FillStyle=2）走"按索引重着色"：SHP 里把**填充区**画成某个
//       调色板索引（默认 14）的颜色，本模块会在绘制底图后，把该索引的像素
//       就地改写成所属方颜色 —— 只认颜色不认几何，任何形状的进度条都适用，
//       也不需要 SHP 区分"空条/满条"帧。
//
// ★ 进度条定位/裁剪都基于【帧矩形】（`SHPStruct::GetFrameBounds`）而非画布尺寸：
//   实证 CC_Draw_Shape 在 0x4af03c 做居中时用的是 `SHP->Width/2 - frame.Left`
//   → DrawSHP 的 `pos` 是**画布左上角**，帧落在 `pos + (帧Left, 帧Top)`。
//   所以若你的 SHP 画布比帧大（帧带 Left/Top 偏移），进度条仍能精确居中、
//   填充也严格沿"进度条本体"从左往右增长。位置不对时调 BattleFlagOffset。
//
// ★ 所属方颜色的取值（进度条填充 / 范围指示圈 / 重着色目标色）：
//   直接取 `HouseClass::Color`（ColorStruct），并用 `Drawing::RGB_To_Int` 转成
//   引擎表面的原生 16bit 颜色 —— 与底层 SHP 的调色板表（`ConvertClass::PaletteData`
//   的 uint16 数组，Phobos 亦用同一手法取色）同一格式。
//
// ★ 计数口径（重要）：
//   - 统计范围：以战旗载体所在格为中心的**格距**（欧氏，格为单位）
//   - 统计对象：除战旗载体自身以外的全部 FootClass（载具 / 步兵 / 飞行器）
//               —— **不含建筑**（否则基地附近的战旗永远换不了手）
//   - 只统计 IsAlive && !InLimbo && IsOnMap 的对象
//
// ★ 战旗载体可以是【单位】也可以是【建筑】（两者都派生自 TechnoClass）：
//   单位 → FootClass::Array；建筑 → BuildingClass::Array（0xA8EB40）。
//   例：把本机制写在中立可占领建筑上（如 rules 的 [CAEXPS] 科技扩张前哨站），
//   则范围内哪一方的地面部队够多，该建筑就逐渐变成那一方的。
//
// ★ 归属判定（每帧一次）：
//   max = 范围内各单位数中的最大值；winners = 达到 max 的所属方个数
//     1) 无任何所属方数量 ≥ Strength（含范围内没有单位）→ 进度归零、目标清空
//     2) winners ≥ 2（并列最多）且 max ≥ Strength        → 【停滞】保持进度与目标不动
//     3) 唯一最大且 max ≥ Strength：
//          · 该所属方 == 战旗当前所属方 → 无需占领，进度归零
//          · 否则 进度 +1；若中途换了所属方 → 进度从 0 重新计时
//          · 进度达到 BattleFlagTime → 调用 SetOwningHouse(该所属方) 完成占领，进度归零
//
// 执行时机：每帧一次，挂在现有共享渲染点 0x4F4583（由 UnitCounter/Body.cpp 转发），
//           逻辑与进度条绘制都在其中完成 —— 与其它模块一致、不新增游戏内 hook。
//
// ★ 范围指示圈是"引擎超武圈"外观的**自绘版本**（挂 0x6D4684，画到 DSurface::Temp）：
//   之所以不再直接调 `Game::DrawRadialIndicator`：那个函数会把整圈一次性画出来，
//   **不会理会战争迷雾**（画在迷雾之上）。自绘版本逐采样点检查迷雾可见性，
//   只画可见的弧段，因此"圈不会穿过迷雾"。
//   每帧采样上限 MaxCircleSamplesPerFrame，异常场景下不会刷爆绘制。
// ===========================================================================

namespace FS
{
	namespace BattleFlag
	{
		/// <summary>范围（格）。</summary>
		static constexpr const char* Key_Range = "BattleFlagRange";
		/// <summary>★启用键 + 触发进度条所需的范围内单位数。</summary>
		static constexpr const char* Key_Strength = "BattleFlagStrength";
		/// <summary>占领耗时（帧）。</summary>
		static constexpr const char* Key_Time = "BattleFlagTime";
		/// <summary>进度条 SHP。</summary>
		static constexpr const char* Key_SHP = "BattleFlagSHP";
		/// <summary>绘制进度条 SHP 所用的色盘（.pal 文件名，可省后缀）。默认 = palette 色盘。</summary>
		static constexpr const char* Key_Pal = "BattleFlagPal";
		/// <summary>进度条抬高像素。</summary>
		static constexpr const char* Key_Offset = "BattleFlagOffset";
		/// <summary>范围指示圈（超武圈）的显示时机。</summary>
		static constexpr const char* Key_Circle = "BattleFlagRangeCircle";
		/// <summary>范围指示圈（超武圈）的可见方。</summary>
		static constexpr const char* Key_CircleView = "BattleFlagCircleView";
		/// <summary>是否只在"占领方与建筑当前所属方敌对"时才触发占领。</summary>
		static constexpr const char* Key_EnemyOnly = "BattleFlagEnemyOnly";
		/// <summary>范围指示圈颜色（R,G,B）；不写 = 跟随所属方颜色。</summary>
		static constexpr const char* Key_CircleColor = "BattleFlagCircleColor";
		/// <summary>进度条填充方式（0=不填充 1=纯色矩形 2=按索引重着色）。</summary>
		static constexpr const char* Key_FillStyle = "BattleFlagFillStyle";
		/// <summary>要重着色的调色板索引（默认 14）。</summary>
		static constexpr const char* Key_FillIndex = "BattleFlagFillIndex";
		/// <summary>纯色填充时相对帧矩形向内缩的像素。</summary>
		static constexpr const char* Key_FillInset = "BattleFlagFillInset";
		/// <summary>建筑已被某所属方拥有时是否整条填充显示该所属方颜色。</summary>
		static constexpr const char* Key_BarWhenOwned = "BattleFlagBarWhenOwned";
		/// <summary>★占领"非中立归属"建筑时，进度条颜色是否做【褪色→缓冲→上色】两段（默认 yes）。</summary>
		static constexpr const char* Key_CaptureFade = "BattleFlagCaptureColorFade";
		/// <summary>★旧所属色【褪完】时的进度百分比（默认 45；即 45% 进度时旧色已全部褪去）。</summary>
		static constexpr const char* Key_CaptureFadePercent = "BattleFlagCaptureFadePercent";
		/// <summary>★旧色褪完 → 新色开始之间的【灰色缓冲期】时长（单位：秒，默认 0.1；
		/// 本项目约定 60 帧 = 1 秒）。</summary>
		static constexpr const char* Key_CaptureBufferTime = "BattleFlagCaptureBufferTime";
		/// <summary>★占领方部队【中途离开范围】时是否保留已涨进度（默认 yes）：
		/// yes = 停滞（进度不清零，等占领方回来接着涨）；
		/// no  = 归零（进度条恢复成原所属方满条）。</summary>
		static constexpr const char* Key_KeepProgress = "BattleFlagKeepProgress";
		/// <summary>★【换人】后进度条"退回灰色点"的速度（倍率，默认 2.0）：
		/// 1 = 一帧移动 1 帧；越大退回越快（每帧移动 RewindRate 帧）。</summary>
		static constexpr const char* Key_RewindRate = "BattleFlagRewindRate";
		/// <summary>★友方占领许可：开启后不论敌友，只要范围内"最多单位方"比"己方（当前所属方）单位数"多就开始占领。</summary>
		static constexpr const char* Key_AllensAttack = "BattleFlagAllensAttack";
		/// <summary>★领先幅度：存在两个及以上所属方时，"最多单位方"需比"第二多所属方"多出多少单位才允许占领（对 AllensAttack 同样生效）。</summary>
		static constexpr const char* Key_AmountLimited = "BattleFlagAmountLimited";
		/// <summary>★单位越多占领越快（开关，默认 no）。开启后超出阈值每多 1 个单位，占领速度按 Percent 提升。</summary>
		static constexpr const char* Key_MoreIsGood = "BattleFlagMoreIsGood";
		/// <summary>★每多 1 个单位占领速度快多少（百分比，默认 5）。</summary>
		static constexpr const char* Key_MoreIsGoodPercent = "BattleFlagMoreIsGoodPercent";
		/// <summary>★占领完成后的空投增援单位（单位类型 ID）。</summary>
		static constexpr const char* Key_ReinforcementType = "BattleFlagReinforcementType";
		/// <summary>★空投增援的数量（默认 1；多个单位会散开投放在战旗周围，不叠在一起）。</summary>
		static constexpr const char* Key_ReinforcementCount = "BattleFlagReinforcementCount";
		/// <summary>★运输机类型（载运并投放增援的运输机）。不写 = 按占领方阵营自动选（读其国家段 ParaDrop.Aircraft）。</summary>
		static constexpr const char* Key_ReinforceTransport = "BattleFlagReinforceTransport";
		/// <summary>★每多少个【步兵】加 1 架运输机（默认 8）。</summary>
		static constexpr const char* Key_ReinforcePerInf = "BattleFlagReinforcePerInfantry";
		/// <summary>★每多少个【坦克】加 1 架运输机（默认 4）。</summary>
		static constexpr const char* Key_ReinforcePerTank = "BattleFlagReinforcePerTank";
		/// <summary>★占领完成后是否空投增援（开关，需配合 BattleFlagReinforcementType）。</summary>
		static constexpr const char* Key_Reinforcement = "BattleFlagReinforcement";

		// ---- BattleFlagFillStyle：进度条填充方式 ----
		static constexpr int Fill_None  = 0;  // 不填充（只画底图）
		static constexpr int Fill_Solid = 1;  // 纯色矩形（所属方颜色 + BattleFlagFillInset）
		static constexpr int Fill_Index = 2;  // 按调色板索引重着色 —— 默认
		static constexpr int DefaultFillStyle = Fill_Index;
		static constexpr int DefaultFillIndex = 14;   // SHP 里表示"填充区"的调色板索引
		static constexpr int DefaultFillInset = 1;
		static constexpr int MaxFillInset = 16;

		// ---- BattleFlagRangeCircle：显示时机 ----
		static constexpr int Circle_Off       = 0;  // 不显示
		static constexpr int Circle_Capturing = 1;  // 仅"正在被占领"（进度 > 0）
		static constexpr int Circle_InRange   = 2;  // 范围内有任一单位
		static constexpr int Circle_Always    = 3;  // 常显（只要该载体启用本机制）—— 默认
		static constexpr int DefaultCircle = Circle_Always;

		// ---- BattleFlagCircleView：可见方 ----
		static constexpr int View_All       = 0;  // 所有人可见 —— 默认
		static constexpr int View_Capturer  = 1;  // 仅"占领方及其盟友"可见
		static constexpr int View_LocalSide = 2;  // 仅"本地玩家方（含盟友）在范围内有单位"时可见
		static constexpr int DefaultCircleView = View_All;

		static constexpr int DefaultRange = 3;
		static constexpr int MaxRange = 10;
		static constexpr int DefaultTime = 120;
		static constexpr int MinTime = 1;
		static constexpr int MaxTime = 36000;
		static constexpr int DefaultOffset = 48;
		static constexpr int MaxOffset = 400;

		// ---- 新增词条默认值 ----
		static constexpr int DefaultAmountLimited = 0;   // 领先幅度默认 0（不额外要求领先）
		static constexpr int MaxAmountLimited = 1000;    // 领先幅度上限，防写错
		static constexpr int DefaultReinforceCount = 1;  // 空投增援数量默认 1
		static constexpr int MaxReinforceCount = 20;     // 增援数量上限，防写错
		// 占领非中立建筑：旧所属色褪完的进度% / 之后灰色缓冲期的【秒数】
		static constexpr int DefaultCaptureFadePercent = 45;         // 45% 进度时旧色已全部褪去
		static constexpr double DefaultCaptureBufferTime = 0.1;       // 褪完后空 0.1 秒（纯灰底）再上新色
		static constexpr double MaxCaptureBufferTime = 10.0;          // 缓冲期上限（秒），防写错
		static constexpr double DefaultRewindRate = 2.0;              // 换人后倒带回退速度（倍率）
		static constexpr double MaxRewindRate = 20.0;                 // 倒带速度上限，防写错
		static constexpr double FramesPerSecond = 60.0;               // 本项目约定：60 帧 = 1 秒
		// 每多少个步兵/坦克加 1 架运输机（用户需求：步兵 8、坦克 4）
		static constexpr int DefaultPerInfantry = 8;     // 每 8 个步兵 +1 架运输机
		static constexpr int DefaultPerTank = 4;         // 每 4 个坦克 +1 架运输机
		// 运输机【最终兜底】机型（前面按阵营自动选失败时才用）。
		// ★ 不能用 CIVP：那不是飞机（地面运输车，不在 [AircraftTypes]）。
		static constexpr const char* DefaultTransportName = "PDPLANE";
		// 单位越多越快：每多 1 个单位提速的默认百分比
		static constexpr int DefaultMoreIsGoodPercent = 5;
		static constexpr int MaxMoreIsGoodPercent = 1000;  // 上限，防写错
		// 空投起始高度（相对地面的 leptons；1 格高 Unsorted::CellHeight=208，这里约 6 格高）
		static constexpr int ReinforceDropHeight = 6 * 208;

		/// <summary>每帧一次：统计 → 推进进度 → 变更所属方 → 绘制进度条。</summary>
		void OnFrame();

		/// <summary>
		/// 绘制"范围指示圈"（超武圈外观，半径 = BattleFlagRange）。
		/// ★ 必须在**战术绘制阶段**调用（挂在 0x6D4684）—— 该函数画到
		///   `DSurface::Temp`，不能在共享渲染点 0x4F4583 调（那里战术画面已合成完）。
		/// ★ 自绘 + 逐点迷雾检查 → 被战争迷雾/黑幕遮住的部分不会显示。
		/// </summary>
		void DrawRangeCircles();

		/// <summary>场景切换时清空（对象指针与类型缓存都会失效）。</summary>
		void ClearAll();

	} // namespace BattleFlag
} // namespace FS
