# 项目结构（FallingStars）

目录按 Phobos 的功能分类法组织：`Ext/<引擎类>/` 挂引擎类扩展，`Misc/` 放不隶属单一
引擎类的功能（一个功能一个文件），`Locomotion/` 放自定义运动类型。

```
FallingStars/
├── FallingStars.sln            # VS2022 解决方案
├── FallingStars.vcxproj        # 工程文件（源文件列表由 gen_project.py 维护）
├── FallingStars.props          # 全局编译选项（/MT, C++20, SYR_VER=2, 包含路径）
├── .editorconfig               # 代码风格（tab / Allman / CRLF）
├── .vsconfig                   # VS 必需组件清单
├── YRpp/                       # 内置：游戏二进制类型头文件（勿手改）
├── scripts/
│   ├── run_msbuild.bat         # 用 vswhere 定位 MSBuild 并构建
│   ├── build_debug.bat
│   ├── build_release.bat
│   ├── clean.bat
│   └── gen_project.py          # 扫描 src/ 刷新 vcxproj 源文件列表
├── tools/SyringeEx/README.md   # 注入器依赖说明
├── docs/
│   ├── Structure.md            # 本文件
│   ├── MultiTrigger.md         # 一个标签挂多条触发 + 事件级 @or
│   ├── EventLogic.md           # 事件级布尔表达式（FA2 里填 "1 and 2 or 3"）
│   ├── Conditions.md           # 触发条件 620-634：击杀数 / 军衔 / 死亡数 / 耐久
│   └── INI-Keys.md             # 新增 INI 键的文档模板
└── src/
    ├── FallingStars.version.h  # 版本号 + 构建戳 + 功能开关 + 示例地址占位
    ├── FallingStars.h/.cpp     # 启动引导 + 场景加载钩子（0x7275D0）
    ├── Startup.cpp             # 示例模块 ExampleModule（自注册 + 横幅 + 读 INI）
    ├── Core/                   # 自包含基础层（不依赖 YRpp 的尽量不依赖）
    │   ├── Module.h            # IModule + ModuleRegistry + REGISTER_MODULE
    │   ├── Extension.h         # Extension<T> + ExtensionContainer<T,Ext>
    │   ├── INIHelpers.h        # FS::INI 空指针安全读取 + Read*Any（Rules→RA2MD）+ FS_INI_READ_*
    │   ├── DrawHelpers.h       # FS::Draw::Rgb565 / SmoothStep / Clamp01 / ClampInt
    │   ├── Logging.h           # FS_LOG(...) 经 OutputDebugStringA 输出
    │   ├── Macro.h             # GET / GET_STACK / LEA_STACK / REF_STACK（无授权守卫）
    │   ├── CsfText.h           # CSF 约定展开：'#'=空格 / '$'=换行（单行版自动截断）
    │   ├── FPUGuard.h          # FpuRoundNearestGuard：浮点解析前强制就近舍入
    │   └── Patch.h             # 运行时补丁 Apply_LJMP / Apply_CALL / Apply_RAW
    ├── Ext/                    # 引擎类扩展
    │   ├── TechnoType/         # Body.h/.cpp + Hooks.cpp（扩展类示例）
    │   ├── Techno/             # Body.h/.cpp —— 战旗占领（UnitCounter 之外的 Techno 行为）
    │   ├── TAction/            # Body.h/.cpp —— 状态快照（动作 527/528）
    │   └── Trigger/            # Body.h/.cpp 多触发 + 事件级 @or；EventLogic.h 布尔表达式（A and B or C）
    ├── Locomotion/
    │   └── RunwayTakeoff.cpp/.h   # 自定义 Locomotor：跑道起飞
    └── Misc/                   # 屏幕 / UI 功能，一个功能一个文件
        ├── UnitCounter.cpp/.h     # 动作 520/521、事件 607-609、共享渲染点 0x4F4583
        ├── EventConditions.cpp/.h # 事件 620-634 求值 + 0x702D40 击杀台账
        ├── ColoredSubtitle.cpp/.h # 动作 526 彩色字幕（[TextEffects] 驱动）
        ├── CinematicBars.cpp/.h   # 动作 530 电影黑幕
        ├── Transitions.cpp/.h     # 动作 536 转场（8 型）
        ├── Panel.cpp/.h           # 动作 531-534 页面系统 + 常驻按钮
        ├── DrawMonitor.cpp/.h     # 每帧 render/blit 计数（诊断用）
        └── DebugNotice.cpp        # Debug 构建的注入提醒弹窗（Release 不编译）
```

## 模块生命周期（`Core/Module.h`）

每个功能模块继承 `FS::IModule` 并在自己 .cpp 末尾 `REGISTER_MODULE(XxxModule)`。
不需要改任何中心登记表。四个可重写钩子：

| 虚函数 | 时机 | 典型用途 |
|---|---|---|
| `OnLoad()` | 进程级，`0x7CD810` 只触发一次 | 打印就绪日志、注册 Locomotor CLSID |
| `OnScenarioClear()` | **每局加载开始时**，先于所有 `OnScenarioLoad` | 丢弃上一局缓存的 `TActionClass*` / `TEventClass*` / `TechnoClass*` / 页面定义 |
| `OnScenarioLoad(CCINIClass*)` | 每局加载时，晚于所有 `OnScenarioClear` | 读地图 INI（`[PageTypes]`、运动类型参数…） |
| `LoadFromINI(CCINIClass*)` | 同上（`OnScenarioLoad` 默认转发到它） | 兼容旧写法，新模块建议直接重写 `OnScenarioLoad` |

`FS::DispatchScenarioLoad(pINI)`（在 `FallingStars.cpp`）就是这两遍：
`ModuleRegistry::ClearAll()` → `ModuleRegistry::LoadScenarioAll(pINI)`。
**两遍的顺序不能反**，否则会在已清空的表里读到半个场景的状态。

已注册模块（12 个）：UnitCounter、ColoredSubtitle、CinematicBars、Transitions、Panel、
BattleFlag、StateSnapshot、MultiTrigger、RunwayTakeoff、DrawMonitor、DebugNotice、Example。

## 模块关系：一个渲染 hub + 一张动作注册表

两个引擎入口各自只能挂一个 hook，处理方式不同：

**① 渲染（`0x4F4583`，`GScreenClass::Render` 内）—— 固定顺序的 hub**

由 `Misc/UnitCounter.cpp` 独占，按固定顺序转发（顺序影响遮挡关系，不能随便调）：

```
BattleFlag::OnFrame        →  CinematicBars::RenderAll  →  Transitions::RenderAll
→  UnitCounter::RenderAll  →  ColoredSubtitle::RenderAll  →  Panel::RenderAll
```

**② 动作（`0x7265C0`，`TriggerClass::FireActions`）—— 一张显式表，住在 UnitCounter**

引擎侧 hook 在 `Misc/UnitCounter.cpp`（Hook 1），函数体是一条 `switch (ActionKind)`，
把每个自定义动作号直接转交所属模块的 `HandleAction`。表就是唯一事实来源：打开文件
能一眼看全 520-536 分别由谁处理，不用再跳第二个文件。

```cpp
case 520: case 521:  FS::UnitCounter::HandleAction(pAction, pHouse);    break;
case 526:            FS::ColoredSubtitle::HandleAction(pAction);        break;
case 527: case 528:  FS::StateSnapshot::HandleAction(pAction, pHouse);  break;
case 530:            FS::CinematicBars::HandleAction(pAction);          break;
case 536:            FS::Transitions::HandleAction(pAction);            break;
case 531: ... 534:   FS::Panel::HandleAction(kind, pAction, pTrigger);  break;
```

同文件的 Hook 2（`0x6DD602`，`TActionClass::LoadFromINI`）决定每个动作号的参数模式，
用两张小表 `IsTextParamAction` / `IsValueParamAction` 表态：

| 参数模式 | 加载期行为 | 适用 |
|---|---|---|
| 文本 | 强制 P1=4 → P2 落进 `TActionClass::Text` | 带字符串参数的动作（520/521/525/526/527/528） |
| 数值 | 捕获 P1 进 `Value2`，再强制 P1=0 → P2 落进 `Value` | 带数值参数的动作（530/531-534/536） |

`Value` 模式**必须**把 P1 归零：引擎的模式 1/2/3/5 handler 会拿 P2 去索引类型数组，
而地图触发器加载期这些数组尚未建立 → 读地址 0 崩溃（实测 0x6DD6BC）。

目前覆盖的 12 个动作号：520/521（UnitCounter）、525（别名，转调原版 11）、
526（ColoredSubtitle）、527/528（StateSnapshot）、530（CinematicBars）、
531-534（Panel）、536（Transitions）。

所以新增**模块**时：生命周期自动生效，只需在渲染转发列表加一行；
新增**动作**时：在 Hook 1 的 switch 加一个 case + 在 Hook 2 的表里表态（文本/数值），
两处都在同一文件内，改完即生效。

hook 地址的分工与避让（与 Phobos / Ares 共存）：

| 地址 | 用途 | 归属文件 | 为何不用更常见的地址 |
|---|---|---|---|
| `0x7265C0` | 动作分发（switch 转交各模块） | `Misc/UnitCounter.cpp` | `0x6DD8B0`（TActionClass::Execute）已被 Phobos 占用 |
| `0x6DD602` | 动作参数解析模式 | `Misc/UnitCounter.cpp` | 引擎唯一的模式位读取点，无替代 |
| `0x726540` | 事件 607-609 / 620-634 求值 | `Misc/UnitCounter.cpp` | `0x71E940`（HasOccured 入口）被 Phobos 占、`0x71E949` 被 Ares 占 |
| `0x702D40` | 击杀 / 损失台账（事件 620-631 的数据源） | `Misc/EventConditions.cpp` | `0x703230`（RegisterKill）是同一逻辑的第二份实现，两处都挂会重复计数 |
| `0x4F4583` | 每帧绘制 | `Misc/UnitCounter.cpp` | `0x4F4480` 在 UI 之前会被覆盖；`0x4F4780` 在鼠标之后会盖鼠标 |
| `0x7275D0` | 场景加载（每局一次） | `FallingStars.cpp` | `0x6870D2` 实测不触发；`0x6870D7` 被 Phobos 占用 |

## 关键数据流

1. **注入**：SyringeEx 把 `FallingStars.dll` 注入 `gamemd.exe`，调用导出的 `SyringeHandshake`。
2. **横幅 + 初始化**：`FallingStars.cpp` 的 `SyringeHandshake` 打印版本横幅，并调用
   `FS::ModuleRegistry::OnLoadAll()`（各模块 `OnLoad`，幂等）。
3. **场景加载**：`0x7275D0`（`TriggerTypeClass::LoadFromINIList`）每局执行一次，钩子函数体调用
   `FS::DispatchScenarioLoad(pINI)` —— 先全校清空、再全校读 INI。
4. **运行时 Hook**：`DEFINE_HOOK` 在指定地址插入 5 字节 `JMP`，跳进 DLL 内的处理函数；
   动作 / 绘制两类共用钩子再向各模块转发。
