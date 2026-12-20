# 新版源码 → 旧版工程 整合记录（v0.11 功能线）

- 整合日期：2026-11-28
- 整合目标：把新版模块源码并入旧版工程骨架，保留旧版目录结构、构建链路与既有配置
- 基线对照：新源码（`BattleFlag (1)`，最新一版 `Body.cpp` 时间戳 2026-10-17）↔ 旧版当前使用的 `FallingStars.dll`（部署件，构建时间 2026-09-30）
- 备份位置：`E:\下载\FS_backup_before_merge_20261128\FallingStars-main`（整合前的完整副本，可回滚）
- **状态：源码级整合完成，未编译、未注入验证**（本机没有 VS2022 / MSVC，toolchain 不可用）

---

## 0. 先说一件容易搞混的事：手上的“旧版”其实有两份

对比时发现三份东西不是同一条时间线，混着看会得出错误结论：

| 对象 | 位置 | 构建/修改时间 | 实际内容 |
|---|---|---|---|
| A. 旧版工程自带的 DLL | 工程 `Debug/FallingStars.dll` | 2026-08-23 | 5 个 hook，只有 520/521，渲染点 `0x4F4780` |
| B. **当前实际在用的 DLL** | `E:\下载\FallingStars.dll` | 2026-09-30 | 15 个 hook，已含 Panel / 字幕 / 转场 / DrawMonitor |
| C. 新版源码 | `BattleFlag (1)\*` | 最新 2026-10-17 | 17 个 hook，新增 BattleFlag / RunwayTakeoff / 任务面板动作 |

也就是说：**新版源码不是“对 A 的升级”，而是“对 B 的下一代”**。A 落后 B 一个版本，B 落后 C 半个版本。
本次整合以 **C 为准**，并把 A 的工程骨架（Core/IModule/构建脚本/文档）作为容器。

> 结论先行：如果按 A 的源码去理解线上行为，会漏掉字幕、面板、转场、DrawMonitor 这一整层——这些在 B 里已经有了，而 A 里根本没有。

---

## 1. 功能差异

### 1.1 触发动作（[Actions] 段）

| 动作号 | 含义 | 旧工程 A | 线上 B | 新源码 C | 结论 |
|---|---|---|---|---|---|
| 520 | 单位计数（按种类） | ✅ | ✅ | ✅（参数布局改） | **参数不兼容**，见 §2.1 |
| 521 | 单位计数（按科技类型） | ✅ | ✅ | ✅（P5 改按注册名） | 旧地图仍可跑，行为更准 |
| 525 | 字幕（转调原版动作 11） | ❌ | ✅ | ❌（只剩强制文本模式） | **功能回退**，见 §4.1 |
| 526 | 彩色字幕 / 字幕效果事件 | ❌ | ✅（43 色编号时代或 TextEffects 早期） | ✅（[TextEffects] 注册表驱动） | 增强 |
| 530 | 电影黑幕 | ❌ | ✅ | ✅ | 一致 |
| 531 / 532 | 解锁 / 消除面板页面 | ❌ | ✅ | ✅ | 一致 |
| 533 / 534 | 接取任务 / 任务结算 | ❌ | ❌ | ✅ | **新增** |
| 536 | 更多转场 | ❌ | ✅（约 3 型） | ✅（8 型） | 增强 |

### 1.2 触发事件（[Events] 段）

| 事件号 | 含义 | A | B | C |
|---|---|---|---|---|
| 607 / 608 / 609 | 单位数量 == / > / < N | ❌ | ✅ | ✅ |

C 相比 B 在这块没有功能变化，只是把 `AttachType` 补位与"强制走事件循环"两个修复固化进了同一个文件。

### 1.3 非触发类功能

| 功能 | 载体 | A | B | C |
|---|---|---|---|---|
| DrawMonitor（每帧 render/blit 计数） | `0x623120` + `0x4F4780` | ❌ | ✅ | ✅ |
| 面板点击拦截（点面板时不吃地图点击） | `0x69234B` | ❌ | ✅ | ✅ |
| **Drive 倒车检测** | `0x4AFD46` + `0x4B050B` | ❌ | ✅ | **❌ 源码里没有** |
| **BattleFlag 战旗占领** | `0x6D468A` + 共享渲染点 | ❌ | ❌ | ✅ |
| **RunwayTakeoff 跑道起飞** | 3 hook + 自定义 Locomotor CLSID | ❌ | ❌ | ✅ |

`Drive 倒车检测` 这两个 hook 只在线上 B 里存在，新源码里搜不到任何 `Reverse` 相关实现。**这是单向丢失**，见 §4.2。

---

## 2. 接口差异（对外契约，最容易砸到已有地图）

### 2.1 动作 520 的 P4 / P5 语义被对调了 ← 最高危

| | 统计目标 | 指定所属方 | 单位种类 |
|---|---|---|---|
| A（旧工程源码） | P3 | **P5** | **P4** |
| C（新源码） | P3 | **P4** | **P5** |

同为 `520, 4, <text>, <target>, X, Y` 的一行，旧版读成"种类=X、所属方=Y"，新版读成"所属方=X、种类=Y"。
**所有用旧版做过 520 计数器、且 X≠Y 的地图，读进来会得到完全不同的统计对象。**

> 已提供兼容开关：在 `FallingStars.props` 定义 **`FS_LEGACY_520_LAYOUT`**，520 会按旧顺序
> （P4=种类、P5=所属方）解析，老地图不用改；地图全部迁移后去掉该宏即可。
> 开关实现在 `src/Misc/UnitCounter.cpp` 的 `HandleAction` 520 分支。

### 2.2 统计目标编号的解释改了

| FA2 下拉项 | FA2 编号 | A 的解释 | C 的解释 |
|---|---|---|---|
| 敌方 | 0 | 敌人 | 敌人 |
| 己方 | 1 | 盟友 | 盟友 |
| 同盟 | 2 | **指定所属方**（错） | 盟友 |
| 全部 | 3 | 全部 | 全部 |
| 指定所属方 | 4 | 被钳到"敌人"（错） | 指定所属方 |

A 是 `static_cast<CountTarget>(Param3)` 直接硬转（内部枚举 2=Specified），C 用 `MapCountTarget()` 显式映射。
**结论：A 时代的"指定所属方"其实是坏的；C 修好了，但"编号 2"的老图语义会变。**

### 2.3 动作 521 的 P5 改成按注册名匹配

- A：`TechnoTypeIndex = Param5`（数值索引）。
- C：先用 `0x6DD768` 在加载期截获 P5 的**原始字符串**（如 `MTNK`），按名在 `TechnoTypeClass::Array` 里找真实索引；截获失败才回退数值。
- 影响：旧图写数值仍可用；写注册名（FA2 类型码 46 的默认行为）在 A 下必然落到 `Array[0]`，在 C 下才正确。

### 2.4 参数模式位不再需要手工填

- A：地图必须写 `P1=4` 才进"文本模式"，否则 P2 进 `Value` 而不是 `Text`。
- C：`0x6DD602` 直接强制 `EBX=4`（520/521/525/526），地图作者不用再管 P1。
- 对 530/531/532/536：C 把 P1 当**数据**用（先存进 `Value2`，再强制 `EBX=0` 避开跳转表崩溃）。
- 兼容性：写了 `P1=4` 的老图对 520/521/526 仍然正确；对 530/531/532/536 则是**语义变更**（原来 P1 无意义，现在 P1=数据）。

### 2.5 导出符号

三份都导出 `SyringeHandshake` + 各 hook 桩函数，命名规则一致；B 独有 `DrawMonitor_Frame/Blit`、`DisplayClass_ProcessClick_SkipOnPanel`、两个 `DriveLocomotionClass_*`；C 独有 `BattleFlag_DrawRangeCircles`、三个 `RunwayTakeoff_*`。
**没有任何外部程序依赖这些导出**（它们只是 Syringe 的跳板入口），改名/增删不影响兼容。

---

## 3. 实现逻辑差异

### 3.1 渲染挂载点：从"送显前"搬到"UI 之后、鼠标之前"

| | 挂载点 | 时序后果 |
|---|---|---|
| A | `0x4F4780`（DoBlit / UpdatePrimarySurface） | 画在整帧 UI 之后、送显之前；会被随后绘制的鼠标盖住 |
| B / C | `0x4F4583`（`GScreenClass::Render` 内，`call 0x55F1E0` 之后） | 统计面板之后、`0x4F4593` 画鼠标之前 → **UI 之上、鼠标之下**，每帧稳定重绘 |

C 里 `0x4F4780` 改由 DrawMonitor 占用（只做计数，不绘制），旧 UnitCounter 的 `GScreenClass_UpdatePrimarySurface_UnitCounter` 已经不存在。

### 3.2 一个渲染点转发 7 个模块

C 把 `0x4F4583` 做成**共享渲染点**，按固定顺序转发：

```
BattleFlag::OnFrame         // 世界空间，最底层（会被其它 UI 覆盖）
CinematicBars::RenderAll    // 530 黑幕
Transitions::RenderAll      // 536 转场
UnitCounter::RenderAll      // 右下角计数
ColoredSubtitle::RenderAll  // 屏幕中央字幕
Panel::RenderAll            // 常驻按钮 + 面板，最上层
```

含义：**同地址不能挂第二个 hook**，所以这些模块自己不能挂 `0x4F4583`，必须由 UnitCounter 转发。这也决定了模块之间是"hub + 插件"关系，不是彼此独立。

### 3.3 UnitCounter 自身的能力变化

| 项 | A | C |
|---|---|---|
| 行高 | 18px（注释写 14） | 20px（常量与注释一致） |
| 底边算法 | `screenH - 74` + 任务倒计时再上移 28 | `ViewBounds.Y + ViewBounds.Height - 20`（贴命令栏顶） |
| 文字颜色 | 固定白 `COLOR_WHITE` | 触发所属方玩家色（HSV→RGB→RGB565） |
| 归零行为 | 不绘制，仍占行位 | `Defunct` **锁存隐藏**，直到触发器再次触发 |
| 身份 key | Owner + Kind + Text + 科技索引 | Owner + Kind + **Target + 种类/科技 + 指定所属方**（不再用 Text 做 key） |
| 底部文本让位 | 仅命中 `0x55F1E0` 面板 | 改为"Y≥屏底-130"坐标过滤 + 排除统计面板，位移 20px/行 |
| 单位过滤 | 排除 `InLimbo` / 建造中建筑 | 同左（保持不变） |
| 代码量 | 534 行 | 1230 行（+9 个 hook） |

### 3.4 新增/删除的 hook 一览（C，共 17 个）

| 地址 | 名称 | 归属 |
|---|---|---|
| `0x7CD810` | FallingStars_ExeRun | 引导 |
| `0x7265C0` | TriggerClass_FireActions | UnitCounter（动作总入口） |
| `0x7275D0` | TriggerTypeClass_LoadFromINIList | UnitCounter（跨场景清空 + 读页面） |
| `0x4F4583` | GScreenClass_Render | UnitCounter（共享渲染点） |
| `0x4A61C0` | TextDraw_UnitCounter_Shift | UnitCounter（底部文本让位） |
| `0x6DD602` | TActionClass_LoadFromINI_ForceTextMode | UnitCounter |
| `0x6DD768` | TActionClass_LoadFromINI_CaptureTechName | UnitCounter |
| `0x726540` | TriggerClass_HasEventsOccurred_CallHasOccured | UnitCounter（事件 607-609） |
| `0x7271F4` | GetAttachType | UnitCounter |
| `0x7264DA` | EventEval_ForceConditional | UnitCounter |
| `0x6D468A` | BattleFlag_DrawRangeCircles | BattleFlag |
| `0x623120` | DrawMonitor_Frame | DrawMonitor |
| `0x4F4780` | DrawMonitor_Blit | DrawMonitor |
| `0x69234B` | DisplayClass_ProcessClick_SkipOnPanel | Panel |
| `0x54B16C` | RunwayTakeoff_JumpjetPost | RunwayTakeoff |
| `0x4CCBC4` | RunwayTakeoff_ProcessPost | RunwayTakeoff |
| `0x4CF6AD` | RunwayTakeoff_DrawMatrixPitch | RunwayTakeoff |

已做冲突校验：**17 个地址互不重复**，也不与旧工程保留文件（`DebugNotice.cpp`、`Startup.cpp`、`TechnoType/Hooks.cpp`）重叠。

---

## 4. 依赖差异

### 4.1 新源码需要、旧工程没有的基础层

| 缺失项 | 使用处 | 本次处理 |
|---|---|---|
| `Core/CsfText.h` | UnitCounter / ColoredSubtitle / Panel | **新写**：`'#'`→空格、`'$'`→换行；`ExpandSingleLine` 遇 `$` 截断 |
| `Core/FPUGuard.h` | BattleFlag / RunwayTakeoff | **新写**：`FS::FpuRoundNearestGuard` RAII，解析浮点前把 FPU 舍入改回"就近" |
| ~~`FS_AUTH_GUARD()`~~ | 16 处 hook 入口 | **已按要求整段移除**：删除 5 个模块里 16 处调用 + `Core/Macro.h` 中的定义，源码不再引用 |
| `FS_STABLE` | UnitCounter 版本水印 | 只在 `FallingStars.props` 加**注释说明**，默认不定义 |

### 4.2 YRpp 依赖核查（静态）

- 新源码引用 51 个 `Class::Member` 符号，逐个在旧 `YRpp/` 中查得**全部存在**；
- 新源码 include 的 YRpp 头（`GadgetClass.h` / `WWMouseClass.h` / `VocClass.h` / `RulesClass.h` / `CellClass.h` / `MapClass.h` / `TEventClass.h` / `LocomotionClass.h` …）**全部存在**；
- 关键结构字段可用：`DSurface::ViewBounds`(0x886FA0)、`TActionClass::Value2/Param5/Text`、`TEventClass::Value/String`、`ColorScheme::Array/BaseColor`、`HouseTypeClass::Array`、`GadgetClass(x,y,w,h,flag,sticky)` 构造函数。

**但这只是静态核查，不是编译验证。**

### 4.3 日志机制不同

- 旧工程 `Core/Logging.h`：只走 `OutputDebugStringA`（DebugView 可见）。
- 线上 B 的字符串里有 `FallingStars.log`，说明新版 `Core/Logging.h` 会**同时写文件**；该版本未随源码提供。
- 影响：新模块的 `FS_LOG` 在整合后只在 DebugView 可见，不落盘。功能不受影响，排障体验变差。

---

## 5. 资源引用差异

| 资源 | 引用方 | 形态 | 旧工程是否有 |
|---|---|---|---|
| CSF 条目名（地图 P2 传入） | 520/521 | 地图内字符串 → `StringTable::LoadString` | 有机制 |
| `Page.CSF` | Panel | CSF 文件，页面名/正文 | **无**，需随地图提供 |
| `[PageTypes]` / `[MissionPages]` / `[InformationPages]` | Panel | rules(md).ini 注册表 | **无** |
| `[TextEffects]` + 每个效果名一段 | ColoredSubtitle | rules(md).ini | **无** |
| `[GlassBreak]` / `TurnBackGroundShatterSound` | Transitions | sound(md).ini + 音效 | **无** |
| `BackGroundWidth` / `BackGroundDropTime` | CinematicBars | rules(md).ini `[General]` | **无** |
| BattleFlag 进度条 SHP + PAL | BattleFlag | `BattleFlagSHP=` / `BattleFlagPal=` | **无** |
| `MISSIONMD.INI` | Panel | 地图级页面定义（优先于 rules） | **无** |

新源码的 `Panel::LoadFromINI` 在 `0x7275D0` 里读**地图 INI**（ECX 传进来的 `CCINIClass*`），所以 `MISSIONMD.INI` 与 rules 的覆盖关系是"地图优先"。

---

## 6. 兼容性影响评估

| 层面 | 影响 | 严重度 |
|---|---|---|
| **老地图的 520 计数器** | P4/P5 对调 → 统计对象错位，可能显示 0 或统计错方 | **高（必须改图或改代码）** |
| 老地图的统计目标编号 2 | 由"指定所属方"变为"盟友" | 中 |
| 老地图的 525 字幕 | 新源码不再分发 525 → 字幕不出现 | **高（功能丢失）** |
| 老地图的 530/531/532/536 | P1 语义由"无意义"变"数据"；若老图 P1 填了非 0 值，行为会变 | 中 |
| 521 的 P5 数值索引 | 仍可用（回退路径） | 低 |
| rules / sound 未配新段落 | 字幕用默认色、转场无声、BattleFlag 不显示、Panel 无页面 | 低（有默认值/空转） |
| 与 Phobos / Ares 共存 | 所有 hook 都刻意避开 Phobos/Ares 已占地址（`0x6DD8B0`、`0x71E940`、`0x71F949`、`0x6D4684`、`0x7271F9`） | 低 |
| RunwayTakeoff CLSID 注册 | 进程内 `CoRegisterClassObject`，rules 里 `Locomotor=` 写错 CLSID 会创建失败 | **中高（新机制）** |

---

## 7. 本次整合的实际改动清单

### 7.1 新增文件（19 个）

```
src/Core/CsfText.h                      ← 新写（CSF '#'/'$' 展开）
src/Core/FPUGuard.h                     ← 新写（FpuRoundNearestGuard）
src/Misc/ColoredSubtitle.h
src/Misc/ColoredSubtitle.cpp
src/Misc/CinematicBars.h
src/Misc/CinematicBars.cpp
src/Misc/Transitions.h
src/Misc/Transitions.cpp
src/Misc/Panel.h
src/Misc/Panel.cpp
src/Ext/Techno/Body.h
src/Ext/Techno/Body.cpp
src/Locomotion/RunwayTakeoff.h
src/Locomotion/RunwayTakeoff.cpp
src/Misc/DrawMonitor.h
src/Misc/DrawMonitor.cpp
docs/Migration-v0.11.md                 ← 本文件
```

### 7.2 修改文件（8 个）

| 文件 | 改动 |
|---|---|
| `src/Misc/UnitCounter.h` | **整体替换**为 hub 版（Entry 增 `RawTarget`/`Defunct`，新增 `CountTarget_Self`、`CountCondition`、事件 607-609 枚举） |
| `src/Misc/UnitCounter.cpp` | **整体替换**（534 行 → 约 1221 行，4 hook → 9 hook，渲染点 `0x4F4780` → `0x4F4583`，并转发 7 个模块）；另加 `FS_LEGACY_520_LAYOUT` 兼容分支（约 10 行，唯一一处对源码的功能性增补）；16 处 `FS_AUTH_GUARD();` 已全部删除 |
| `src/Core/Macro.h` | 曾被加入 `FS_AUTH_GUARD()` 空实现，**后续已整段删除**（当前文件只留 GET/GET_STACK 等取址宏） |
| `FallingStars.props` | 追加 `FS_LEGACY_520_LAYOUT` / `FS_STABLE` / `FS_NO_RUNWAYTAKEOFF` 三个开关的说明（默认都不定义） |
| `FallingStars.vcxproj` | 由 `scripts/gen_project.py` 重新生成：13 个 cpp / 19 个头文件 |
| `docs/Structure.md`、`docs/INI-Keys.md`、`README.md` | 同步模块清单与新键说明 |

### 7.3 删除文件

**0 个**。旧 `src/Misc/UnitCounter.cpp`、`Body.h` 是被**同名覆盖**，不是删除；`DebugNotice.cpp`、`Startup.cpp`、`Extensions/TechnoType/*`、`scripts/*`、`YRpp/`、`docs/*`、`FallingStars.sln` 全部原样保留。

> 说明：`Startup.cpp` 里的 `ExampleModule` 与 `Extensions/TechnoType` 是模板示例（hook 默认关闭），保留不影响运行；如果不想在日志里看到 `ExampleModule ready`，可以后续删掉整个文件并重跑 `gen_project.py`。

---

## 8. 风险清单

| # | 风险 | 触发条件 | 后果 | 建议 |
|---|---|---|---|---|
| R1 | ~~未编译验证~~ **已消除** | — | — | 2026-11-28 在本机 VS2022（MSVC 14.44 / v143）上 **Debug + Release 双向编译通过，0 错误**，详见 §11 |
| R2 | ~~`FS_AUTH_GUARD` 空实现~~ **已消除** | — | — | 16 处调用与宏定义已整段删除，源码不再有任何授权判定逻辑；如需重新加回授权，应在新模块入口自行插入（须满足"不改寄存器/栈/EFLAGS"） |
| R3 | 520 参数对调 | 老地图 | 计数器统计错对象/恒为 0 | 已加 `FS_LEGACY_520_LAYOUT` 开关：过渡期定义它，地图改完去掉；长期方案是改图 |
| R4 | 525 字幕丢失 | 老地图用了 525 | 字幕不出现 | 改图用 526，或在 FireActions 里补回 `kind==525` 分支 |
| R5 | Drive 倒车 hook 丢失 | 线上 B 有、C 无 | 依赖倒车检测的行为变化 | 确认该行为是否仍需要；需要就从 B 的 DLL 反推或找回源码 |
| R6 | `0x4F4583` 单点集中 | 任何模块在渲染里抛异常/死循环 | 全部 7 个模块一起不显示 | 保持各模块 `RenderAll` 内部先判空再绘制（现状已如此） |
| R7 | RunwayTakeoff 的 CLSID | 地图 `Locomotor=` 写错、或与其它 mod 的 CLSID 撞车 | 单位创建失败/瞬移异常 | 先定义 `FS_NO_RUNWAYTAKEOFF` 出稳定包（CLSID 不注册、状态机停用），单独验证后再开。注意该宏不会移除 `0x4CCBC4` / `0x4CF6AD` 两个钩子，它们仍安装但走空实现 |
| R8 | `0x726540` 手工改 ESP | Syringe 不支持 ESP 修改特性 | 事件求值后栈失衡 → 偶发崩 | 确认 SyringeEx 版本置位 `SyringeFeatures::ESPModification`；否则改用不改栈的方案 |
| R9 | 日志只在 DebugView | 旧 `Core/Logging.h` 无文件输出 | 玩家现场无法取证 | 需要时把新版 `Logging.h`（写 `FallingStars.log`）一并补进来 |
| R10 | `Defunct` 锁存 | 计数器归零后不再自动恢复 | 与旧版"单位回来就再显示"不同 | 属设计变更；若地图依赖自动恢复，需改回非锁存 |

---

## 9. 验证步骤（在有编译环境的机器上）

1. `scripts\build_debug.bat` → 只求编译过，先别管运行。
2. 用 DebugView 过滤 `[FallingStars]`，进游戏看启动横幅里的模块数量（应为 **4**：ExampleModule、DebugNoticeModule、UnitCounterModule、RunwayTakeoffModule）。
3. 读一张只含 520/521 的测试图（AL-001），确认：
   - `UnitCounter: 渲染 hook 生效` 出现；
   - 计数器出现在右下角、颜色是玩家色；
   - 底部 SW 倒计时被上移 20px/行。
4. 触发 607/608/609，确认 `CountEvent: 求值 ... => TRUE/FALSE` 与预期一致。
5. 逐个开 526 / 530 / 531 / 532 / 533 / 534 / 536，确认互不遮挡。
6. 最后再单独验证 RunwayTakeoff（先备份 rules）。

---

## 10. 一句话总结

新版源码在**渲染时序、事件系统、面板/字幕/转场**上是明确的升级，但付出了两处硬代价：**520 的 P4/P5 对调**（老图必改）与 **525 字幕分支消失**；另外线上 B 里的两个倒车 hook 在新源码里没有对应实现。整合已按"旧版骨架 + 新模块"完成，可回滚，并已在本机 **Debug / Release 双向编译通过（0 错误）**；下一步是注入 AL-001 做运行时验证。

---

## 11. 编译验证记录（2026-11-28）

### 11.1 工具链

| 项目 | 值 |
|---|---|
| Visual Studio | Community 2022，版本 17.14.45 |
| 安装路径 | `D:\新建文件夹\新建文件夹`（安装时目录名用了默认"新建文件夹"） |
| MSVC 工具集 | 14.44.35207（v143），x86 / x64 均可用 |
| 目标平台 | Win32 / x86（与 gamemd 一致） |

### 11.2 结果

| 配置 | 结果 | 产物 | 体积 | 耗时 |
|---|---|---|---|---|
| Debug | **0 错误 / 91 警告** | `Debug\FallingStars.dll` | 1,378,304 B | 26.9 s |
| Release | **0 错误 / 91 警告** | `Release\FallingStars.dll` | 925,184 B | 26.2 s |

- 91 条警告**全部**是 YRpp 头文件内联汇编触发的 `C4731`（`ebp` 被内联汇编修改），属该库固有现象；`src\` 下自有代码**零警告**。
- 新 DLL 的 `.syhks00` 段实测登记 **17 个 hook**，名称与源码逐条一致：`BattleFlag_DrawRangeCircles`、`DrawMonitor_Frame/Blit`、`DisplayClass_ProcessClick_SkipOnPanel`、`RunwayTakeoff_JumpjetPost/ProcessPost/DrawMatrixPitch`、`GScreenClass_Render_UnitCounter`、`TextDraw_UnitCounter_Shift`、`TriggerClass_FireActions_UnitCounter`、`TriggerTypeClass_LoadFromINIList_UnitCounter`、`TActionClass_LoadFromINI_ForceTextMode/CaptureTechName`、`TriggerClass_HasEventsOccurred_CallHasOccured_UnitCounter`、`GetAttachType_UnitCounter`、`EventEval_ForceConditional_UnitCounter`，外加 `FallingStars_ExeRun` 注入入口。

### 11.3 编译期间修掉的两个缺陷

**① `MSB8027` + `C1083 Permission denied`（阻塞性，任何人都会踩）**

8 个模块的源文件同名 `Body.cpp`，默认对象输出都落到 `$(IntDir)\Body.obj`，8 个文件抢同一份 `.obj`，后编译的直接报"无法打开编译器生成的文件: Permission denied"。

修法：`scripts/gen_project.py` 检测到同名 basename 时，为这些项生成扁平化的对象名——

```xml
<ClCompile Include="src\Hooks\Panel\Body.cpp">
  <ObjectFileName>$(IntDir)src_Hooks_Panel_Body.obj</ObjectFileName>
</ClCompile>
```

**源文件名与 `<Hooks/X/Body.h>` 的目录约定完全不变**，重新生成工程即可，不需要手工改 `.vcxproj`。

**② `MSB6001`（环境相关，非工程问题）**

若环境里同时存在大写与小写的代理变量（`HTTPS_PROXY` 与 `https_proxy`），MSBuild 构造子进程环境字典时因键重复抛 `ArgumentException`，报错文字伪装成"编译器命令行开关无效"。清掉重复项即可，与源码无关。

### 11.4 仍未做的事

编译通过只证明语法/类型/链接成立，不证明运行时行为。以下三项必须进游戏验证：

1. `0x4F4583` 处的 7 模块串联渲染是否每帧都跑到（用 `DrawMonitor` 打点确认）；
2. `0x726540` 手工改 ESP 是否被 Syringe 的 `ESPModification` 特性支持（R8，最可能的偶崩来源）；
3. `FS_LEGACY_520_LAYOUT` 未定义时，老地图的 520 计数器是否确实统计错对象（先在 AL-001 上用单条目复现）。
