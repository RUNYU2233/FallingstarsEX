# 新增 INI 键文档模板

每新增一个可被 INI 读取的键，请在本文件中追加一条记录，格式如下。
（字段含义与 Phobos 的 `New-or-Enhanced-Logics.md` 对齐，便于迁移与审查。）

---

## `[SectionName]`

### `YourKeyName`

- **默认值**：`false`
- **适用类型**：`TechnoType` / `BuildingType` / `WeaponType` / `Global` / ...
- **取值类型**：`boolean` | `integer` | `double` | `string` | `list`
- **作用对象**：该键影响哪个游戏对象 / 全局行为
- **说明**：用一两句话解释语义。
- **示例**：
  ```ini
  [YourSection]
  YourKeyName=yes
  ```

---

## 示例（模板自带）

### `[FallingStars]`

#### `ExampleEnabled`

- **默认值**：`false`
- **适用类型**：`Global`
- **取值类型**：`boolean`
- **作用对象**：由 `ExampleModule` 在 `LoadFromINI` 中读取，仅作演示。
- **示例**：
  ```ini
  [FallingStars]
  ExampleEnabled=yes
  ```

#### `TechnoTypeExampleFlag`

- **默认值**：`false`
- **适用类型**：`TechnoType`
- **取值类型**：`boolean`
- **作用对象**：由 `TechnoTypeExt::ExtData::LoadFromINIFile` 读取（演示用，写在固定 section）。
- **示例**：
  ```ini
  [FallingStars]
  TechnoTypeExampleFlag=yes
  ```

---

# v0.11 功能线新增键（整合时补录）

以下键全部由 `src/Ext/`、`src/Misc/`、`src/Locomotion/` 下的模块读取。为便于检索，按"读取位置"分组，用表格而非单键模板；
新增键时请继续往下追加。

## 全局开关（rules / rulesmd，`[FallingStars]` 段）

| 键 | 默认 | 类型 | 说明 |
|---|---|---|---|
| `PanelEnabled` | `yes` | bool | 面板系统总开关。`no` = 不注册页面、不注入演示页、不绘制按钮、不响应 531-534 |

## 彩色字幕（rules，`[TextEffects]` + 每个效果名一段）

`[TextEffects]` 是注册表，序号从 1 开始，值是效果名：

```ini
[TextEffects]
1=Default
2=Alert

[Default]
TextColourRGB=255,255,255   ; 基准色
TextBlinking=no             ; 是否做 7 色平滑渐变
TextComein=None             ; 出入场：None / Fading / UpToDown / Random
```

动作 526 的三个参数分别指定 `()`、`[]`、`<>` 三组括号内文字所用的效果序号。

### 地编下拉显示名（可选，不改 CSF）

FA2 的动作 526 下拉显示为 `序号 - 效果名 - 中文名`。中文名**不需要**写进 CSF，
把映射放进地编目录的 `FALanguage_Customized.ini` 即可（`FALanguage.ini` 的
`[Include]` 已预留该文件，且排在最后加载，同名键覆盖先前的定义）：

```ini
[Chinese-RenameID]
Default=默认字幕
Alert=警示字幕
```

键是**效果名**（`[TextEffects]` 里写的那个，不是序号），大小写按原样。
FA2sp 的 `QueryUIName` 读完 `UIName` / `Name` 之后，会用注册名再查
`[<语言>-RenameID<剧场>]` 与 `[<语言>-RenameID]`，命中即覆盖。
只写无后缀段对所有剧场生效；某个剧场要单独叫法时再加
`[Chinese-RenameIDTEM]` 之类的段。

| 全局键（`[FallingStars]`） | 默认 | 说明 |
|---|---|---|
| `MessageDisplayInCenter` | `no` | 字幕是否强制居中（键名与 Phobos 对齐） |
| `MessageApplyHoverState` | `no` | 是否套用消息悬停态配色 |

### 「文本效果」节（新增）

上面那套「注册表 + 每个效果名一段」的写法**原样保留**，一行都不用改。
新增的是一个**单节即可自描述**的写法，把颜色、闪烁、出场和动画节奏全放在一起：

```ini
[文本效果]
; —— 全局动画参数（可选，不写=内置默认）——
TextComein=UpToDown      ; 全局兜底出场：None / Fading / UpToDown / Random
BlinkPeriod=24           ; 7 色渐变一整圈帧数
DecodeFrames=30          ; Random 故障解码总帧数
TypeSpeed=1              ; 打字机每个字占几帧
FadeIn=12                ; Fading 淡入帧数
FadeOut=12               ; Fading 淡出帧数
TTL=300                  ; 显示帧数；0=沿用引擎 MessageDuration×900 的旧算法
UpDownDrop=18            ; UpToDown 入场起点：锚点上方像素
UpDownLine=18            ; UpToDown 让位下移像素
UpDownFadeIn=10          ; UpToDown 入场淡入帧数
UpDownOutFrames=8        ; UpToDown 让位离场帧数
LeaveStep=3              ; 非 COD 离场每帧下移像素
LineHeight=20            ; 左上角堆叠行高

; —— 效果定义：序号=名字[,R,G,B[,TextBlinking[,TextComein]]] ——
1=RedCOD,230,40,40,no,UpToDown
2=Brown,165,110,50
3=Purple,180,90,210,yes
4=PureCOD           ; 只写名字 → 属性全部回落到同名效果段 [PureCOD]
```

**节名**：`[TextEffectDefs]`、`[文本效果]` 三种写法等价，任意一种都认。
中文名同时支持 ANSI/GBK 与 UTF-8 两种存档编码（DLL 里是两个字节常量分别比对），
所以无论 rules 存成哪种编码都能命中。**建议优先用 ASCII 的 `[TextEffectDefs]`** ——
它不受文件编码影响，也不会被某些编辑器的编码转换搞坏。

**效果定义的可选字段**

| 位置 | 键 | 缺省 | 说明 |
|---|---|---|---|
| 1 | 效果名 | — | 必填。找不到同名段也能工作，因为颜色可全部内联 |
| 2–4 | `R,G,B` | 回落同名段 → 再回落到 `255,255,255` | 0–255，越界自动夹取 |
| 5 | `TextBlinking` | 回落同名段 → `no` | `yes` 时在该效果自己的 7 色表上平滑渐变 |
| 6 | `TextComein` | 回落同名段 → `None` | `None` / `Fading` / `UpToDown` / `Random` |

字段是**逐项回落**的：写了 RGB 但没写 Blinking，Blinking 仍会去同名段里找。
所以 `1=RedCOD,230,40,40` 和旧的 `1=RedCOD` + `[RedCOD]` 可以混着用。

**优先级**（从高到低）

1. `[文本效果]` 里的内联字段
2. 同名效果段（`[RedCOD]` 之类）
3. 内置默认（白 / 不闪 / `None`）

同一序号在两边都出现时，`[文本效果]` 覆盖 `[TextEffects]` 那一条。
同一 ini 里 `[文本效果].TextComein` 覆盖 `[TextEffects].TextComein`；
一旦新节给了全局出场，后续兜底 ini 里的旧值不会再把它冲掉。

**`TTL` 的两种模式**

- `TTL=0`（默认）：沿用旧算法 —— 取 `RulesClass+0x14C0`（`MessageDuration`）× 900 帧，
  再夹到 60–300 帧，异常回退 300。
- `TTL>0`：直接采用该值（夹到 1–36000 帧），不再看 `MessageDuration`。
  想「字幕停留更久」就调这个，不用去改全局 `MessageDuration`。

**为什么要清洗行内注释**

`CCINIClass::ReadString` **不会**剥掉行内 `;` 注释。旧写法

```ini
1=RedCOD        ; 红色 COD 式字幕（红 + 下移轮播）
```

读出来是 `RedCOD        ; 红色 COD 式字幕（红 + 下移轮播）` 这一整串，再拿它去找
`[RedCOD        ; ...]` 段必然找不到，颜色/闪烁/出场就全部落回默认（白字、无动画）。
本版读取时会先按 `;` 截断并去首尾空白，**这类旧写法现在能正常生效了**；
效果名确实需要带 `;` 的极端情况不存在，所以这个清洗是无损的。

动作 526 的 P3/P4/P5 仍然填**序号**，与本节定义一一对应。

## 电影黑幕 / 转场（rules，`[General]`）

| 键 | 默认 | 类型 | 说明 |
|---|---|---|---|
| `BackGroundWidth` | 内置 | int | 黑幕条宽度（像素） |
| `BackGroundDropTime` | 内置 | int | 黑幕落下时长（帧） |
| `TurnBackGroundShatterSound` | 内置 | string | 破碎转场（536 类型 3）使用的音效 ID，对应 `[GlassBreak]` 段 |

## 页面系统（rules 与 **MISSIONMD.INI**，地图优先）

三个注册表段：`[PageTypes]`（页面定义）、`[MissionPages]`（任务页索引）、`[InformationPages]`（信息页索引）。
每个页面在自有段里配置：

| 键 | 类型 | 说明 |
|---|---|---|
| `UIName` | string | CSF 条目名（页面标题） |
| `PageCSF` | string | CSF 条目名（页面正文，支持 `$` 换行） |
| `IsMission` | bool | 是否为任务页（只有任务页能被 533/534 接取与结算） |

正文缺失时会回退到 `Page.CSF`；任务结算文本固定为 CSF 的
`CompleteStandardEasy` / `CompleteStandardNormal` / `CompleteStandardHard` / `CompleteFailed`。

## 战旗占领（rules，**写在建筑自己的段**，如 `[GAPOWR]`）

`BattleFlagStrength` 是启用键：不写或为 0 时该建筑没有战旗。

| 键 | 类型 | 说明 |
|---|---|---|
| `BattleFlagRange` | int | 占领判定半径（格） |
| `BattleFlagStrength` | int | ★启用键：范围内需要多少单位才开始推进 |
| `BattleFlagTime` | int | 占领耗时（帧） |
| `BattleFlagSHP` / `BattleFlagPal` | string | 进度条 SHP / 色盘 |
| `BattleFlagOffset` | int | 进度条抬高像素 |
| `BattleFlagRangeCircle` / `BattleFlagCircleView` / `BattleFlagCircleColor` | int/string | 范围圈显示时机 / 可见方 / 颜色 |
| `BattleFlagFillStyle` / `BattleFlagFillIndex` / `BattleFlagFillInset` | int | 进度条填充方式 / 重着色索引 / 内缩 |
| `BattleFlagBarWhenOwned` | bool | 已被占领时是否整条填充所属方色 |
| `BattleFlagCaptureColorFade` / `...FadePercent` / `...BufferTime` | bool/int/double | 占领时旧色褪去 → 灰缓冲 → 新色上色 |
| `BattleFlagKeepProgress` / `BattleFlagRewindRate` | bool/double | 离开范围后进度是否保留 / 回退速率 |
| `BattleFlagAllensAttack` | bool | 是否只在"占领方与当前所属方敌对"时推进（同 `BattleFlagEnemyOnly`） |
| `BattleFlagAmountLimited` / `BattleFlagMoreIsGood` / `...Percent` | bool/int | 范围内单位数上限 / 越多越快 |
| `BattleFlagReinforcement` / `...Type` / `...Count` / `...Transport` / `...PerInfantry` / `...PerTank` | bool/string/int | 占领成功后是否刷援军及配置 |

## 跑道起飞（rules，**写在飞行器自己的段**，如 `[BEAG]`）

| 键 | 默认 | 类型 | 说明 |
|---|---|---|---|
| `RunwayTakeoff` | `no` | bool | ★启用键 |
| `RunwayTakeoffPitch` / `...PitchUp` / `...PitchDown` / `...PitchRate` | yes/内置 | bool/double | 姿态（抬头/低头/变化速率） |
| `RunwayTakeoffLoiter` / `...LoiterRadius` / `...LoiterSpeed` / `...LoiterStep` | no/内置 | bool/int | 盘旋行为 |
| `Acceleration` / `ClimbAcceleration` / `RunwayTakeoffClimbRate` / `RunwayTakeoffDescendRate` | 内置 | double | 加速度 / 爬升率 / 下降率 |
| `VMCL` / `AirborneFlightSpeed` / `DropLength` | 内置 | double/int | 最小速度 / 起飞速度 / 减速距离 |
| `RunwayTakeoffDescendHeight` / `...FinalDrop` / `...Touchdown` | 内置 | int | 进近保持高度 / 最后减速距离 / 触地段 |
| `RunwayTakeoffForceLand` / `...AlwaysControl` / `...AutoDock` | yes | bool | 交还落地 / 全程接管 / 到位自动找机场 |

> 该模块会向进程注册一个自定义 `Locomotor` CLSID；不想用时在
> `FallingStars.props` 定义 `FS_NO_RUNWAYTAKEOFF`：不注册 CLSID、状态机停用、
> `0x54B16C` 遥测钩子不安装（`0x4CCBC4` / `0x4CF6AD` 两个钩子仍安装但走空实现）。

---

# v0.12 新增：独立配置文件

以下键**不在** `rules(md).ini` / 地图里，而是读**游戏根目录的 `FallingStars.ini`**
（与 `gamemd.exe` 同级）。文件不存在时全部按默认值运行，不影响任何功能。
详细机制见 `docs/MultiTrigger.md`。

## `[MultiTrigger]` —— 一个标签挂多条触发

| 键 | 默认 | 类型 | 说明 |
|---|---|---|---|
| `Enable` | `yes` | bool | 总开关；关掉后完全走原版行为（只取 [Tags] 行里的第一个触发名） |

```ini
[MultiTrigger]
Enable=yes
```

**持久性不再改写。** 早期版本用 `ForcePersistent` 把多触发标签强制改成
`Persistent(2)`，代价是 `Persistent` 分支不会禁用命中的触发 → 事件持续为真
（8「任何事件」、33「被选中」）就每帧重放，即"无限触发"。现在保留地图里写的
原值，只拦掉收尾的「摘标签 `0x6E549F`」与「删标签 `0x6E54ED`」，由引擎自己
把命中的那一条 `TriggerClass` 置为禁用（`0x726720`）——每条触发各执行一次。

保活是**有条件**的：链上还有 `Destroyed == false` 的触发才不摘不删，全部跑完
（或链已空）就放开走原版收尾。所以「单次」标签仍然是**一次性**的——多条触发
全跑完标签会自己从单位上消失，不会因为本模块变成永久标签。

`ForcePersistent` 键已废弃，写了也会被忽略（日志有提示）。

> 触发不写在这里，写在地图 `[Tags]` 行里：`ID=持久性,标签名,触发1,触发2,…`
> 需要改的不是 FA2 的代码，是那个标签的「触发」输入框：把多个触发名用逗号连起来填进去。


---

# 触发结果 ↔ FA2 参数 ↔ INI 条目（2026-11-29 补齐）

> 本节是 **FA2 侧的权威映射**，对应 `FAData_TriggerAndScript.ini` 的
> `[Chinese-ActionsRA2]` / `[English-ActionsRA2]` 两段。
> 每条动作记录必须保持 **14 段**：`名称,P1..P9,描述,0,1,动作号`，
> 且**描述里不能出现半角逗号**——FA2 用 `SplitString(s,13)` 切分，
> 多一个逗号就会把后续字段吃掉，参数框会消失或错位。

## 1. 参数类型码

| 码 | FA2 含义 | 用在本项目的位置 |
|---|---|---|
| `0` | 未使用 | P1（模式位；DLL 在 `0x6DD602` 强制成文本模式 4，地图作者不用填） |
| `2` | 所属方 | 520/521/527/528 的「指定所属方」 |
| `6` | 数值 | 目标/种类/页面序号/类型/帧数 |
| `13` | 文本 | CSF 条目名（520/521/526）或状态槽名（527/528） |
| `39` / `46` | 科技类型 | 中英文段各自映射到注册表 8；521 的 P5、527/528 的 P6 |

## 2. 动作一览

| 动作 | 名称 | P1..P9 类型 | 参数映射 | INI / CSF 依赖 |
|---|---|---|---|---|
| 520 | 单位计数器（按种类） | `0,13,6,2,6,0,0,0,0` | P2=文本（CSF 条目名，空=内置「当前数量：」）· P3=统计目标 · P4=指定所属方 · P5=单位种类 | CSF（P2 指向的条目）；无 rules 键 |
| 521 | 单位计数器（按科技类型） | `0,13,6,2,46,0,0,0,0` | P2=文本 · P3=统计目标 · P4=指定所属方 · P5=科技类型（注册名） | 同上 |
| 526 | 彩色字幕 | `0,13,6,6,6,0,0,0,0` | P2=字幕文本（CSF 条目名）· P3=() 内效果序号 · P4=[] 内效果序号 · P5=<> 内效果序号 | `[TextEffects]` + 效果段；`[FallingStars] MessageDisplayInCenter`；正文来自 CSF |
| 527 | 记录状态 | `0,13,6,2,6,46,0,0,0` | P2=槽名 · P3=筛选目标 · P4=指定所属方 · P5=单位种类 · P6=科技类型（可空） | 无（参数即全部配置） |
| 528 | 回溯状态 | `0,13,6,2,6,46,0,0,0` | 与 527 相同（槽名必须一致） | 无 |
| 530 | 电影黑幕 | `6,0,0,0,0,0,0,0,0` | P1=停留帧数（0/空=240；<0=不停留） | `[General] BackGroundWidth` / `BackGroundDropTime` |
| 531 | 解锁情报页面 | `6,6,0,0,0,0,0,0,0` | P1=页面序号 · P2=面板（1 任务 / 2 信息） | `[PageTypes]` `[MissionPages]` `[InformationPages]` 与页面段 |
| 532 | 移除情报页面 | `6,6,0,0,0,0,0,0,0` | 与 531 相同 | 同上 |
| 533 | 接取 / 取消接取任务 | `6,6,0,0,0,0,0,0,0` | P1=页面序号 · P2=1 接取 / 2 取消 | 同上（页面必须 `IsMission=yes`） |
| 534 | 任务结算（完成 / 失败） | `6,6,0,0,0,0,0,0,0` | P1=完成文本 1-4 · P2=1 成功 / 2 失败 | 同上 + `CompleteStandard*` / `CompleteFailed` |
| 536 | 更多转场 | `6,0,0,0,0,0,0,0,0` | P1=转场类型 1-8 | `[General] TurnBackGroundTime1..8` / `TurnBackGroundShatterSound` |

数值枚举：

- **统计 / 筛选目标（P3）**：`0`=敌方 · `1`=己方 · `2`=同盟 · `3`=全部 · `4`=指定所属方（此时 P4 生效）。
- **单位种类（P5）**：`0`=全部 · `1`=载具 · `2`=步兵 · `3`=飞行器 · `4`=舰船 · `5`=建筑。
- **526 效果序号（P3/P4/P5）**：`[TextEffects]` 的注册序号，从 1 起；`0` 或未注册 = 不套用效果（白色）。
- **536 转场类型（P1）**：`1` 渐隐渐显 · `2` 上下黑屏 · `3` 玻璃碎裂 · `4` 电视雪花 · `5` 旋转坠落 · `6` 信号干扰 · `7` 白场淡出 · `8` 闪电闪光。

## 3. 各动作读取的 INI 条目明细

### 520 / 521 —— 单位计数器

| 来源 | 键 | 默认 | 说明 |
|---|---|---|---|
| CSF | P2 填的条目名 | — | 显示前缀；P2 为空时用内置「当前数量：」。CSF 里 `#`=空格、`$`=换行（计数器单行，只取首行） |
| — | — | — | 其余全靠动作参数，无 rules 键 |

### 526 —— 彩色字幕

| 段 | 键 | 默认 | 说明 |
|---|---|---|---|
| `[TextEffects]` | `1`…`N` = 效果名 | — | 注册表，序号从 1 起；P3/P4/P5 填的就是这个序号 |
| `[TextEffects]` | `TextComein` | `None` | 整条字幕的出场方式：`None` / `Fading` / `UpToDown` / `Random` |
| `[效果名]` | `TextColourRGB` | `255,255,255` | 基准色 R,G,B（0-255） |
| `[效果名]` | `TextBlinking` | `no` | 7 色平滑渐变 |
| `[效果名]` | `TextComein` | `None` | 该效果自带出场（不写则用全局） |
| **`[文本效果]`** / `[TextEffectDefs]` | `1`…`N` = `名字[,R,G,B[,Blink[,Comein]]]` | — | 新增：单节内联定义，覆盖 `[TextEffects]` 同序号 |
| **`[文本效果]`** | `BlinkPeriod` / `DecodeFrames` / `TypeSpeed` | 24 / 30 / 1 | 新增：动画节奏（帧） |
| **`[文本效果]`** | `FadeIn` / `FadeOut` | 12 / 12 | 新增：Fading 淡入淡出帧数 |
| **`[文本效果]`** | `TTL` | `0` | 新增：显示帧数；`0` = 沿用 `MessageDuration×900` |
| **`[文本效果]`** | `UpDownDrop` / `UpDownLine` / `UpDownFadeIn` / `UpDownOutFrames` / `LeaveStep` | 18 / 18 / 10 / 8 / 3 | 新增：UpToDown 与让位动画的像素/帧数 |
| **`[文本效果]`** | `LineHeight` | `20` | 新增：左上角堆叠行高 |
| `[FallingStars]` | `MessageDisplayInCenter` | 空（不居中） | `yes` = 字幕居中显示 |
| `[FallingStars]` | `MessageDisplayInCenter.BoardOpacity` | `40` | 居中底板不透明度 0-100 |
| `[FallingStars]` | `MessageDisplayInCenter.LabelsCount` | `6` | 居中时标签行数（≥1） |
| `[FallingStars]` | `MessageDisplayInCenter.RecordsCount` | `12` | 居中时记录行数（≥4） |
| `[FallingStars]` | `MessageApplyHoverState` | `no` | 是否套用消息悬停态配色 |
| CSF | P2 填的条目名 | — | 字幕正文；括号标记本身不绘制 |

> 顺序注意：P3 → `()`，P4 → `[]`，P5 → `<>`。旧版 FA2 描述把 P4/P5 写反过，已修正。
>
> 「文本效果」节的完整写法与优先级见前文 **彩色字幕 → 「文本效果」节（新增）**。
> 现有 `[TextEffects]` + 效果段的老写法无需任何修改，两者可混用。
> 自检：`python tools/validate_text_effects.py <rules文件> --selftest`。

### 527 / 528 —— 记录 / 回溯状态

无任何 INI 键。状态槽由 P2 的字符串在 DLL 堆内按名创建（上限 64 个），
快照包含科技类型、所属方、坐标、血量 / 最大血量、老兵等级、朝向、当前任务。
528 是「可撤销开关」：第 1 次复原、第 2 次撤销复原、第 3 次再复原。

### 530 —— 电影黑幕

| 段 | 键 | 默认 | 范围 | 说明 |
|---|---|---|---|---|
| `[General]` | `BackGroundWidth` | `10` | 0-45 | 黑幕单边高度（占指挥区高度百分比） |
| `[General]` | `BackGroundDropTime` | `60` | 1-600 | 滑入 / 滑出各占的帧数（60 帧 = 1 秒） |

> 只读 `rulesmd.ini`（`INI_RA2MD`），不读地图。P1 的停留帧数在动作里给。

### 531 / 532 / 533 / 534 —— 页面与任务

| 段 | 键 | 说明 |
|---|---|---|
| `[PageTypes]` | `<序号>=<页面段名>` | 页面注册表，注册顺序 = 531/532/533 用的页面序号 |
| `[MissionPages]` | `<序号>=<页面段名>` | 任务面板引用（引用段含 `UIName` 会自动注册） |
| `[InformationPages]` | `<序号>=<页面段名>` | 信息面板引用 |
| `[页面段名]` | `UIName` | 页面标题（CSF 条目名）；**没有它就不算页面** |
| `[页面段名]` | `Page.CSF` | 页面正文（CSF 条目名，支持 `$` 换行） |
| `[页面段名]` | `IsMission` | `yes` = 任务页；只有任务页能被 533/534 处理 |
| `[页面段名]` | `CompleteStandardEasy` / `...Normal` / `...Hard` | 534 的 P1=1/2/3 使用的结算文本（CSF 条目名） |
| `[页面段名]` | `CompleteFailed` | 534 的 P1=4 使用的失败文本（CSF 条目名） |
| `[FallingStars]` | `PanelEnabled` | `no` = 整个页面系统停用（不注册、不绘制、不响应 531-534） |

> 页面数据读「地图 INI 优先、MISSIONMD.INI 兜底」。

#### 地编里的页面序号下拉

531/532/533 的 P1 在 FA2 里是下拉（参数类型 `PageIndex`，类型码 569），
显示为 `序号 - 页面段名 - 标题`，标题取自页面段 `UIName` 指向的 CSF 条目。
序号不是随便排的，FA2sp 逐条复刻了 DLL 的注册顺序：

```
地图[PageTypes] → MISSIONMD[PageTypes]
→ 地图[MissionPages] → 地图[InformationPages]
→ MISSIONMD[MissionPages] → MISSIONMD[InformationPages]
```

引用列表里「子节含 `UIName`」的会被自动注册（与 `ReadRefs` 同款判定），
所以只写 `[MissionPages]` 而不写 `[PageTypes]` 也能出现在下拉里。
地编打开地图时会按需读一次游戏根目录的 `MISSIONMD.INI`；读不到就只算地图内的页面。

> 下拉为空 = 当前地图还没注册任何页面（子节缺 `UIName` 的不算）。
> 此时仍可手填序号，但建议先补 `UIName`，否则游戏内也不会注册。

### 536 —— 更多转场

| 段 | 键 | 默认 | 说明 |
|---|---|---|---|
| `[General]` | `TurnBackGroundTime1`…`Time8` | 类型 1/2/3/4/6 = 180；类型 5 = 60；类型 8 = 120 | 各类型时长（帧，60 帧 = 1 秒，范围 1-3600） |
| `[General]` | `TurnBackGroundShatterSound` | `GlassBreak` | 类型 3 的碎裂音效（sound(md/mo).ini 注册名） |

> 先读 `rules(md).ini`，读不到再读 `RA2MD.INI`。

## 4. 配套事件（非触发结果，供对照）

| 事件 | 含义 | 参数 |
|---|---|---|
| 607 | 单位数量 == N | P2=比较值 N（所属方由触发器决定） |
| 608 | 单位数量 > N | 同上 |
| 609 | 单位数量 < N | 同上 |

事件定义在 `FAData_UnitCounter_607_Events.ini` 与
`[Chinese-EventsRA2]` 段，与 520/521 的计数口径一致。
