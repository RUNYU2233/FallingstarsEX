# 记录状态 / 回溯状态（触发结果 527 / 528）

> 模块：`src/Ext/TAction/`（`Body.cpp` / `Body.h`）
> 分发与清理：复用 `UnitCounter` 的 `0x7265C0`（FireActions）、`0x7275D0`（LoadFromINIList）、
> `0x6DD602`（强制文本模式）三个钩子；模块自身只额外挂 `0x6DD77D`（P6 注册名截获）。

---

## 1. 编号选择

当前工程已占用的触发结果编号：

| 编号 | 模块 |
|---|---|
| 520 / 521 | UnitCounter（单位计数 / 科技类型计数） |
| 525 | 字幕显示（转调原版动作 11） |
| 526 | ColoredSubtitle（彩色字幕） |
| 530 / 531 / 532 / 533 / 534 | CinematicBars / Panel（黑幕、页面系统） |
| 536 | Transitions（更多转场） |

`527` / `528` 在工程内与 FA2 现有动作表中均为空号（FA2 的 527/528 只出现在**事件**段——
Phobos 的"局部变量比较"事件，与动作编号互不影响），因此：

- **不修改、不复用任何既有编号**，现有地图与 FA2 定义零影响；
- 事件 607/608/609、动作 520/521/525/526/530-534/536 全部保持原语义。

---

## 2. 参数布局

地图 `[Actions]` 行：`ID=<动作>,P1,P2,P3,P4,P5,P6`
（P1 为引擎的参数解析模式位，DLL 在 `0x6DD602` 强制成 4 = 文本模式，**地图无需手填**）

| 参数 | 含义 | FA2 类型码 | 说明 |
|---|---|---|---|
| P2 | **状态槽名** | 13（文本） | 即"局部变量名"。同名 = 同一个槽；留空按 `0` 处理；大小写不敏感、最长 31 字符 |
| P3 | 筛选目标 | 6（整数） | 0=敌方 / 1=己方 / 2=同盟 / 3=全部 / 4=指定所属方；越界或负值按 3=全部。**0 是合法的"敌方"**，要全图请显式选「全部」 |
| P4 | 指定所属方 | 2（所属方下拉） | 仅 P3=4 时生效，语义与 520 的 P4 完全一致（按 `HouseTypeClass::Array` 索引解析） |
| P5 | 单位种类 | 6（整数） | 0=全部 / 1=载具 / 2=步兵 / 3=飞行器 / 4=舰船 / 5=建筑（同动作 520） |
| P6 | 科技类型 | 46（科技类型下拉） | 注册名（如 `MTNK`），留空 = 不限；填写后**以科技类型为准**，P5 仅作兜底 |

判定口径与 520 的计数完全一致：跳过已死亡 / `InLimbo`（工厂内、运输载具内）单位，
跳过建造动画中（`BState == Construction`）的建筑。

---

## 3. 行为

### 527 记录状态

1. 取 P2 名字定位（或新建）状态槽；槽上限 64 个，超出只记日志；
2. 按 P3/P4/P5/P6 收集当前地图上的单位，逐个保存快照；
3. 覆盖该槽旧内容，并把"开关"复位为**未复原**（同时丢弃旧的撤销快照）；
4. 单槽最多 512 个实体，超出截断并记日志。

快照字段：科技类型、所属方、世界坐标、当前血量、类型最大血量、老兵等级、
朝向（`PrimaryFacing` 的 BAM 原始值）、当前任务编号。

### 528 回溯状态

同名槽为**可撤销开关**（状态记在槽内，与触发次数无关）：

| 第 N 次触发 | 动作 |
|---|---|
| 第 1 次 | 先给"当前地图上符合条件的单位"拍**现场快照**（存为撤销快照）→ 清除这些单位 → 按记录快照重建 → 标记为"已复原" |
| 第 2 次 | 清除"当前地图上符合条件的单位"（即上次复原出来的那批）→ 把现场快照重建回来 → 标记为"未复原" |
| 第 3 次 | 回到第 1 次（重新拍现场、重新复原） |

- 槽不存在（没先 527 过）：只记日志，不动地图；
- 记录快照为空也是合法状态（= 清空该区域），此时第 1 次触发只清场，第 2 次把清掉的单位还原；
- 重建时坐标会按当前地形地面高度抬升（只抬不埋），格子无效则跳过该单位。

**不恢复的内容**：攻击/移动/采集等任务的目标与路径（没有快照也不安全）、弹药、
护盾、AE、乘客清单、建筑升级插件。复原出来的单位默认按 `Guard` 待命
（仅当快照里的任务是 `Guard` / `Sleep` 时才重新套用）。

---

## 4. FA2 注册

把下面两行加进 FA2 的 `FAData_TriggerAndScript.ini` 的 `[Chinese-ActionsRA2]`
（英文界面加到 `[English-ActionsRA2]`，ID 必须与 `#` 一致）：

```ini
527=记录状态（单位快照）,0,13,6,2,6,46,0,0,0,把 P3/P4/P5/P6 筛选出的单位保存到 P2 指定的状态槽（同名槽重复记录=覆盖旧快照）。,0,1,527
528=回溯状态（可撤销）,0,13,6,2,6,46,0,0,0,按同样条件回溯 P2 状态槽：第1次清除当前单位并按快照重建，第2次清除重建单位并还原现场（撤销复原）。,0,1,528
```

字段顺序（与 FA2 注释一致）：`描述, P1..P9 类型, 说明, 用于TS, 用于RA2, ID`。

`P2=13` 文本、`P4=2` 所属方、`P6=46` 科技类型这三项是关键；`P3/P5` 用 6（整数输入）。

---

## 5. 实现要点

- **状态存储**：`std::map<std::string, Slot>`（`Slot` 含 `Saved` / `Undo` / `Restored` / `HasUndo`），
  只活在本 DLL 堆内；
- **清理**：`ModuleRegistry::ClearAll()` 统一分发，入口有两处 ——
  `TriggerTypeClass::LoadFromINIList`（`0x7275D0`，新场景）与
  `ScenarioClass` 读档入口（`0x683613`，读 `.sav`）；同时清空 P6 注册名缓存
  （防止 `TActionClass*` 跨场景 / 跨读档失效）；
- **删除单位**：`Limbo() → UnInit() → GameDelete()`（Ares 惯例）；删除前用
  `IsInArray` 复核指针仍在 `TechnoClass::Array` 内（宿主 `UnInit` 会连带处理乘客，
  收集到的乘客指针可能已失效）；
- **创建单位**：`Type->CreateObject(Owner)` → `++Unsorted::ScenarioInit` →
  `Unlimbo(坐标, 朝向)` → `--Unsorted::ScenarioInit`（与 BattleFlag 空投同一套流程）；
- **P6 注册名**：`TActionClass::LoadFromINI` 的 P6 `atoi` 调用点 `0x6DD77D` 截获原始
  token（`[ESP+0]`，`EBP` = `TActionClass*`），做法与 `0x6DD768` 截获 521 的 P5 完全相同；
  纯数字 token 按 `TechnoTypeClass::Array` 序号解释。

---

## 6. 日志（DebugView）

```
[FallingStars] StateSnapshot: 记录槽 "wave1" 目标=3 种类=1 类型=(不限) -> 12 个单位
[FallingStars] StateSnapshot: 复原槽 "wave1"：清除 5，重建 12（记录 12）
[FallingStars] StateSnapshot: 撤销复原槽 "wave1"：清除 12，还原 5
[FallingStars] StateSnapshot: 回溯失败，状态槽 "wave1" 尚未记录
[FallingStars] StateSnapshot: 截获动作527科技类型 pAction=... 名=MTNK
```

---

## 7. 存档 / 读档行为

**结论：状态槽不写入存档，读档后会全部失效（这是有意为之）。**

| 场景 | 结果 |
|---|---|
| 存档 | 不影响。`.sav` 只序列化引擎自己的对象图，DLL 堆里的 `Slots` 与 `s_typeNames` 不在其中，存档不会变大、不会损坏 |
| 退出游戏后读档 | 新进程里 `Slots` 为空 → 528 只打一条"尚未记录"日志，不动地图，地图停在存档时的状态 |
| 不退出游戏直接读档 | 读档入口会调用 `ModuleRegistry::ClearAll()`（见下），槽同样被清空 → 行为与上一条一致 |

### 为什么需要显式清理

读档**不走** `TriggerTypeClass::LoadFromINIList`（`0x7275D0`）。反汇编 `0x599A1D`：

```
cmp [ebp+arg_0], bl
jnz loc_599B1D          ; arg_0 != 0（读档）→ 跳过新场景分支
...
0x599A56  call sub_686B20   ; 新场景：清旧场景 + LoadFromINIList
0x599B1D  ...
0x599B23  call sub_683610   ; 读档：直接读 .sav 二进制
```

所以原先只有"新场景"会清空模块缓存；读档时上一局的
`TechnoClass*` / `TActionClass*` / `HouseClass*` 全部失效，但模块登记表还在。
`FallingStars.cpp` 因此在读档入口 `0x683613`（`mov eax, 2BBh`，5 字节）补了一个钩子：

```cpp
DEFINE_HOOK(0x683613, FallingStars_SaveGameLoad, 0x5)
{
    FS::ModuleRegistry::ClearAll();   // 与 0x7275D0 同一条清理路径
    R->EAX(0x2BB);                    // 重放被覆盖的 mov
    return 0;
}
```

这一处同时保护了所有模块（BattleFlag / Transitions / RunwayTakeoff …），
不只 StateSnapshot。

### 已知限制：读档后 P6 科技类型失效

P6 的注册名（如 `MTNK`）是加载期从 INI 的原始 token 截获的，引擎只把
`atoi` 结果存进 `Param6`（注册名 → 0）。读档时 `TActionClass` 从 `.sav`
重建、不重新解析 INI，token 无法恢复 → 读档后再触发 527/528，P6 退化为
"不限科技类型"。

- 需要跨读档仍按类型筛选时，请改用 **P5 种类**（载具/步兵/飞行器/舰船/建筑）；
- 或在 P6 直接填 `TechnoTypeClass::Array` 的**数字序号**（引擎存进 `Param6`，
  读档后仍有效）。

---

## 8. 验证结论

| 项 | 结果 |
|---|---|
| 新增源文件编入工程（`scripts/gen_project.py`） | 代码位于 `src/Ext/TAction/Body.cpp` / `Body.h`（重构后），已入列 |
| `scripts/build_debug.bat`（VS2022 / MSVC 14.44 / Debug /MTd） | **0 error / 0 warning**（含新增读档钩子） |
| 产物 | `Debug/FallingStars.dll` 重建成功，`.syhks00` 含 `0x7275D0` / `0x683613` / `0x6DD77D` |
| 游戏内实测 | **未测试**（需要地图挂 527/528 实跑，验证快照重建与撤销两条路径） |
