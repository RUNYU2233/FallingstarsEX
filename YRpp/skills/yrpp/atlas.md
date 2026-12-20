# YRpp File Atlas

One-line meaning for each header. Format: `path` — **EN** / **CN**

Blitters/ and bulky FileFormats helpers are omitted here (graphics blitter specializations); see those folders directly if needed.

## Core hierarchy

| File | EN | CN |
|------|----|----|
| AbstractClass.h | Root of most game objects; RTTI, coords, Update | 多数游戏对象基类；RTTI、坐标、Update |
| AbstractTypeClass.h | Root of type/rules objects | 类型/规则对象基类 |
| ObjectClass.h | Selectable/drawable map objects | 可选中/可绘制的地图对象 |
| ObjectTypeClass.h | Type data for ObjectClass | Object 的类型数据 |
| TechnoClass.h | Armed, owned, buildable units/buildings | 有主、可建造、可武装的单位/建筑 |
| TechnoTypeClass.h | Shared techno type rules | 共通 Techno 类型规则 |
| FootClass.h | Mobile technos (infantry/vehicle/aircraft) | 可移动 Techno |
| MissionClass.h | Mission / order state machine piece | 任务/指令状态相关 |
| RadioClass.h | Radio contact / enter-transport protocol | 无线电联络/进运输协议 |

## Concrete instances & types

| File | EN | CN |
|------|----|----|
| InfantryClass.h / InfantryTypeClass.h | Infantry instance / type | 步兵实例/类型 |
| UnitClass.h / UnitTypeClass.h | Vehicle instance / type | 载具实例/类型 |
| AircraftClass.h / AircraftTypeClass.h | Aircraft instance / type | 飞机实例/类型 |
| BuildingClass.h / BuildingTypeClass.h | Building instance / type | 建筑实例/类型 |
| BulletClass.h / BulletTypeClass.h | Projectile instance / type | 抛射体实例/类型 |
| AnimClass.h / AnimTypeClass.h | Animation instance / type | 动画实例/类型 |
| OverlayClass.h / OverlayTypeClass.h | Overlay cells (walls, tracks, …) | 覆盖物 |
| TerrainClass.h / TerrainTypeClass.h | Terrain objects (trees, …) | 地形对象 |
| SmudgeClass.h / SmudgeTypeClass.h | Scorches / craters | 弹坑/焦痕 |
| VoxelAnimClass.h / VoxelAnimTypeClass.h | Voxel debris animations | 体素碎片动画 |
| ParticleClass.h / ParticleTypeClass.h | Particles | 粒子 |
| ParticleSystemClass.h / ParticleSystemTypeClass.h | Particle systems | 粒子系统 |
| HouseClass.h / HouseTypeClass.h | Player/AI house / country type | 玩家方/国家类型 |
| SideClass.h | Side (Allied/Soviet/Yuri grouping) | 阵营 |
| SuperClass.h / SuperWeaponTypeClass.h | Superweapon instance / type | 超级武器 |
| WeaponTypeClass.h | Weapon rules | 武器规则 |
| WarheadTypeClass.h | Warhead rules | 弹头规则 |
| TiberiumClass.h | Tiberium / ore types | 矿石类型 |

## Combat / support systems

| File | EN | CN |
|------|----|----|
| EBolt.h | Electric bolt visuals | 磁能电弧视觉 |
| LaserDrawClass.h | Laser draw primitives | 激光绘制 |
| RadBeam.h | Rad/chrono beam visuals | 辐射/超时空光束 |
| RadSiteClass.h | Radiation sites | 辐射场 |
| WaveClass.h | Sonic/mag wave projectiles | 音波等波类 |
| DiskLaserClass.h | Disk laser | 飞碟激光 |
| BombClass.h / BombListClass.h | Crazy Ivan bombs | 疯狂伊文炸弹 |
| CaptureManagerClass.h | Mind control links | 心控管理 |
| SlaveManagerClass.h | Slave miner links | 奴隶矿车管理 |
| SpawnManagerClass.h | Spawnee aircraft/missiles | 子机管理器 |
| ParasiteClass.h | Parasite logic | 寄生 |
| TemporalClass.h | Chrono warhead freeze | 超时空冻结 |
| AirstrikeClass.h | Airstrike targeting | 空袭 |
| EMPulseClass.h | EMP pulse | 电磁脉冲 |
| IonBlastClass.h / Ion.h | Ion / lightning-storm related | 离子/闪电风暴相关 |
| LineTrail.h | Line trails | 拖尾线 |
| SpotlightClass.h | Spotlights | 探照灯 |
| BuildingLightClass.h | Building lights | 建筑灯光 |
| LaserDrawClass.h | Laser drawing | 激光绘制对象 |

## Map / world

| File | EN | CN |
|------|----|----|
| MapClass.h | Map singleton, cells, queries | 地图单例 |
| CellClass.h | One map cell | 单个格子 |
| CellSpread.h | Cell spread helpers | 范围格子辅助 |
| DisplayClass.h | Display / tactical display base | 显示/战术显示 |
| TacticalClass.h | Tactical viewport rendering | 战术视口绘制 |
| IsometricTileClass.h / IsometricTileTypeClass.h | Iso tiles | 等距图块 |
| TubeClass.h | Tunnels | 隧道 |
| WaypointPathClass.h | Waypoint paths | 路径点 |
| AircraftTrackerClass.h | Air unit tracking helper | 飞行单位追踪 |
| LightSourceClass.h | Light sources | 光源 |
| VeinholeMonsterClass.h | Veinhole monster | 藤蔓洞怪物 |
| Kamikaze.h | Kamikaze tracking | 神风相关 |

## AI / scripting / triggers

| File | EN | CN |
|------|----|----|
| TeamClass.h / TeamTypeClass.h | AI teams | AI 小队 |
| ScriptClass.h / ScriptTypeClass.h | AI scripts | AI 脚本 |
| TaskForceClass.h | Task forces | 特遣队 |
| AITriggerTypeClass.h | AI triggers | AI 触发 |
| TriggerClass.h / TriggerTypeClass.h | Map triggers | 地图触发器 |
| TagClass.h / TagTypeClass.h | Tags on objects | 标签 |
| TActionClass.h | Trigger actions | 触发动作 |
| TEventClass.h | Trigger events | 触发事件 |
| PlanningTokenClass.h | Planning mode tokens | 计划模式 |
| NeuronClass.h | Neural AI bits | 神经 AI 相关 |

## Locomotors

| File | EN | CN |
|------|----|----|
| LocomotionClass.h | Locomotor COM base | 运动方式基类 |
| DriveLocomotionClass.h | Wheeled/tracked drive | 地面驾驶 |
| WalkLocomotionClass.h | Infantry walk | 步行 |
| JumpjetLocomotionClass.h | Jumpjet | 气垫/喷气 |
| HoverLocomotionClass.h | Hover | 悬浮 |
| FlyLocomotionClass.h | Fly | 飞行 |
| ShipLocomotionClass.h | Ship | 舰船 |
| TeleportLocomotionClass.h | Chrono teleport | 超时空传送 |
| TunnelLocomotionClass.h | Subterranean | 地下 |
| DropPodLocomotionClass.h | Drop pod | 空降舱 |
| RocketLocomotionClass.h | Rocket | 火箭运动 |

## UI / input / sidebar

| File | EN | CN |
|------|----|----|
| SidebarClass.h | Sidebar | 侧边栏 |
| MouseClass.h / WWMouseClass.h | Mouse | 鼠标 |
| Surface.h | Drawing surfaces | 绘图表面 |
| Drawing.h | Drawing helpers | 绘制辅助 |
| GadgetClass.h / ControlClass.h / LinkClass.h | UI gadgets | UI 控件 |
| ShapeButtonClass.h / ToggleClass.h / SliderClass.h | Buttons/sliders | 按钮/滑条 |
| GaugeClass.h / TriColorGaugeClass.h | Gauges | 计量条 |
| EditClass.h / DropListClass.h / CheckListClass.h / ColorListClass.h / ListClass.h | List/edit controls | 列表/编辑控件 |
| TextLabelClass.h | Text labels | 文本标签 |
| CCToolTip.h / ToolTipManager.h | Tooltips | 提示框 |
| MessageListClass.h | In-game messages | 游戏内消息 |
| WWMessageBox.h | Message boxes | 对话框 |
| InputManagerClass.h | Input | 输入管理 |
| UI.h | UI odds and ends | UI 杂项 |
| ProgressScreenClass.h / LoadProgressManager.h / LoadOptionsClass.h | Load UI | 读档界面 |
| PreviewClass.h | Map preview | 地图预览 |
| RadarClass.h / RadarEventClass.h | Radar | 雷达 |
| PowerClass.h | Power UI/logic glue | 电力相关 |
| OwnerDraw.h | Owner-draw helpers | 自绘辅助 |

## Session / rules / scenario

| File | EN | CN |
|------|----|----|
| RulesClass.h | rules(md).ini runtime | rules 运行时 |
| ScenarioClass.h | Current scenario/map state | 当前关卡/地图状态 |
| SessionClass.h | Multiplayer/session state | 会话/联机状态 |
| GameOptionsClass.h / GameModeOptionsClass.h | Options | 游戏选项 |
| CampaignClass.h | Campaign | 战役 |
| MPGameModeClass.h / MPTeams.h | MP modes/teams | 联机模式/队伍 |
| FactoryClass.h | Production factories | 工厂生产 |
| SwizzleManagerClass.h | Savegame pointer swizzling | 存档指针重定位 |

## Audio / media / files

| File | EN | CN |
|------|----|----|
| Audio.h | Audio interfaces | 音频 |
| VocClass.h | Sound effects (.voc) | 音效 |
| VoxClass.h | EVA voices | EVA 语音 |
| ThemeClass.h | Music themes | 音乐主题 |
| FileSystem.h / MixFileClass.h / CCFileClass.h | MIX/VFS files | MIX/文件 |
| CCINIClass.h | INI reader | INI 读取 |
| PCX.h | PCX images | PCX 图 |
| StringTable.h | CSF strings | CSF 字符串表 |
| Theater.h | Theaters | 地形包/剧场 |
| ConvertClass.h / ColorScheme.h | Palettes / house colors | 色盘/阵营色 |
| AlphaShapeClass.h / AlphaLightingRemapClass.h | Alpha shapes/lighting | Alpha 形状/光照 |

## Network / platform

| File | EN | CN |
|------|----|----|
| WinsockInterfaceClass.h / UDPInterfaceClass.h / IPX.h / IPXManagerClass.h | Net backends | 网络后端 |
| WOLAPIInterfaces.h | Westwood Online API | WOL 接口 |
| PacketClass.h | Packets | 数据包 |
| EventClass.h | Network/game events | 游戏事件 |
| CommandClass.h | Hotkey commands | 热键命令 |
| CopyProtection.h / CD.h / GetCDClass.h | CD/copy protection | 光盘/保护 |
| VersionClass.h / SystemData.h | Version/system | 版本/系统信息 |

## Math / memory / helpers

| File | EN | CN |
|------|----|----|
| YRPPCore.h | Core typedefs + R0/RX/NOVTABLE | 核心宏与类型 |
| YRPP.h | Umbrella include | 总包含头 |
| ASMMacros.h | JMP/push/pop asm macros | 汇编跳转宏 |
| Syringe.h | Syringe register helpers (hooks) | Syringe 寄存器辅助 |
| Memory.h | Game allocators | 游戏内存分配 |
| YRAllocator.h | Allocator helpers | 分配器 |
| YRMath.h / YRMathVector.h / Matrix3D.h | Math | 数学 |
| GeneralDefinitions.h | Enums/constants | 枚举/常量 |
| GeneralStructures.h / BasicStructures.h / SpecificStructures.h | Structs (Coord, Color, …) | 结构体 |
| ArrayClasses.h / IndexClass.h / QueueClass.h / PriorityQueueClass.h / HashTable.h / Dictionary.h / GenericList.h | Containers | 容器 |
| Helpers/*.h | Cast, iterators, VTable, templates, … | 辅助工具 |
| Facing.h / Dir.h | Facing/direction | 朝向 |
| Timer.h / TransitionTimer.h / StageClass.h / FPSCounter.h | Timers/stages | 计时/阶段 |
| Randomizer.h / DiscreteDistributionClass.h / DiscreteSelectionClass.h | RNG / weighted picks | 随机/加权 |
| CRC.h / CRT.h / Conversions.h / Fundamentals.h / Unsorted.h / Vault.h / GameStrings.h / GameClasses.h | Misc engine glue | 杂项引擎粘合 |
| TargetClass.h | Target abstraction | 目标抽象 |
| BounceClass.h | Bounce physics helper | 弹跳辅助 |
| Powerups.h | Crate powerups | 箱子奖励 |
| Notifications.h / Interfaces.h / YRCom.h / YRDDraw.h | COM/DDraw/interfaces | COM/DDraw/接口 |
| Pipes.h / Straws.h | Stream pipes/straws | 流管道 |
| EvadeClass.h | Evade helper | 规避 |
| BeaconClass.h / BeaconManagerClass.h | Beacons | 信标 |
| BitFont.h / BitText.h / Wstring.h | Font/text | 字体/文本 |
| NeuronClass.h | (see AI) | （见 AI） |
| Fixed* (if present) | Platform fixes | 平台修正 |

## How to use this atlas

1. Know the gameplay concept → find the row → open `YRpp/<File>`.  
2. For blitters (`YRpp/Blitters/*`): specialized surface blitters; only touch if RE/graphics work requires it.  
3. When adding a **new** header to YRpp upstream, **update this atlas** in the same change.
