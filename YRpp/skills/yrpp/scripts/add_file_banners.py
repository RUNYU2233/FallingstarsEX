#!/usr/bin/env python3
"""Insert bilingual [YRpp] file banners into YRpp headers.

Usage:
  python add_file_banners.py [--dry-run] [--root PATH]
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

# Relative to YRpp root → (EN, CN)
ATLAS: dict[str, tuple[str, str]] = {
    "AbstractClass.h": ("Root of most game objects; RTTI, coords, Update.", "多数游戏对象基类；RTTI、坐标、Update。"),
    "AbstractTypeClass.h": ("Root of type/rules objects.", "类型/规则对象基类。"),
    "ObjectClass.h": ("Selectable/drawable map objects.", "可选中/可绘制的地图对象。"),
    "ObjectTypeClass.h": ("Type data for ObjectClass.", "Object 的类型数据。"),
    "TechnoClass.h": ("Armed, owned, buildable units and buildings.", "有主、可建造、可武装的单位与建筑。"),
    "TechnoTypeClass.h": ("Shared techno type rules.", "共通 Techno 类型规则。"),
    "FootClass.h": ("Mobile technos (infantry/vehicle/aircraft).", "可移动 Techno（步兵/载具/飞机）。"),
    "MissionClass.h": ("Mission / order related base.", "任务/指令相关基类。"),
    "RadioClass.h": ("Radio contact / enter-transport protocol.", "无线电联络/进运输协议。"),
    "InfantryClass.h": ("Infantry instance.", "步兵实例。"),
    "InfantryTypeClass.h": ("Infantry type rules.", "步兵类型规则。"),
    "UnitClass.h": ("Vehicle instance.", "载具实例。"),
    "UnitTypeClass.h": ("Vehicle type rules.", "载具类型规则。"),
    "AircraftClass.h": ("Aircraft instance.", "飞机实例。"),
    "AircraftTypeClass.h": ("Aircraft type rules.", "飞机类型规则。"),
    "BuildingClass.h": ("Building instance.", "建筑实例。"),
    "BuildingTypeClass.h": ("Building type rules.", "建筑类型规则。"),
    "BulletClass.h": ("Projectile instance.", "抛射体实例。"),
    "BulletTypeClass.h": ("Projectile type rules.", "抛射体类型规则。"),
    "AnimClass.h": ("Animation instance.", "动画实例。"),
    "AnimTypeClass.h": ("Animation type rules.", "动画类型规则。"),
    "HouseClass.h": ("Player / AI house instance.", "玩家/AI 方实例。"),
    "HouseTypeClass.h": ("Country / house type rules.", "国家/方类型规则。"),
    "WeaponTypeClass.h": ("Weapon rules.", "武器规则。"),
    "WarheadTypeClass.h": ("Warhead rules.", "弹头规则。"),
    "EBolt.h": ("Electric bolt visual arcs (IsElectricBolt).", "磁能电弧视觉（IsElectricBolt）。"),
    "SpawnManagerClass.h": ("Spawnee aircraft / missile manager.", "子机/子机导弹管理器。"),
    "MapClass.h": ("Map singleton and spatial queries.", "地图单例与空间查询。"),
    "CellClass.h": ("Single map cell.", "单个地图格子。"),
    "RulesClass.h": ("Runtime rules(md).ini data.", "rules(md).ini 运行时数据。"),
    "ScenarioClass.h": ("Current scenario / map state.", "当前关卡/地图状态。"),
    "Syringe.h": ("Syringe hook register helpers.", "Syringe 钩子寄存器辅助。"),
    "YRPPCore.h": ("Core typedefs and R0/RX/NOVTABLE macros.", "核心类型与 R0/RX/NOVTABLE 宏。"),
    "YRPP.h": ("Umbrella include for YRpp.", "YRpp 总包含头。"),
    "ASMMacros.h": ("Assembly jump / stack macros.", "汇编跳转与栈宏。"),
    "LaserDrawClass.h": ("Laser drawing primitives.", "激光绘制对象。"),
    "RadBeam.h": ("Rad / chrono beam visuals.", "辐射/超时空光束视觉。"),
    "TacticalClass.h": ("Tactical viewport rendering.", "战术视口绘制。"),
    "SidebarClass.h": ("Sidebar UI.", "侧边栏 UI。"),
    "Surface.h": ("Drawing surfaces.", "绘图表面。"),
    "GeneralDefinitions.h": ("Engine enums and constants.", "引擎枚举与常量。"),
    "GeneralStructures.h": ("Common structs (Coord, Color, …).", "通用结构体（坐标、颜色等）。"),
    "ArrayClasses.h": ("DynamicVectorClass and related containers.", "DynamicVectorClass 等容器。"),
    "LocomotionClass.h": ("Locomotor COM base.", "运动方式 COM 基类。"),
    "SuperClass.h": ("Superweapon instance.", "超级武器实例。"),
    "SuperWeaponTypeClass.h": ("Superweapon type rules.", "超级武器类型规则。"),
    "TeamClass.h": ("AI team instance.", "AI 小队实例。"),
    "TeamTypeClass.h": ("AI team type.", "AI 小队类型。"),
    "ScriptClass.h": ("AI script instance.", "AI 脚本实例。"),
    "ScriptTypeClass.h": ("AI script type.", "AI 脚本类型。"),
    "FactoryClass.h": ("Production factory logic.", "工厂生产逻辑。"),
    "CaptureManagerClass.h": ("Mind-control capture links.", "心灵控制链路。"),
    "SlaveManagerClass.h": ("Slave miner links.", "奴隶矿车链路。"),
    "TemporalClass.h": ("Chrono warhead freeze link.", "超时空弹头冻结链路。"),
    "BombClass.h": ("Crazy Ivan bomb instance.", "疯狂伊文炸弹实例。"),
    "BombListClass.h": ("Global bomb list.", "炸弹全局列表。"),
    "WaveClass.h": ("Sonic / mag-style waves.", "音波等波类武器。"),
    "DiskLaserClass.h": ("Disk laser.", "飞碟激光。"),
    "RadSiteClass.h": ("Radiation site.", "辐射场。"),
    "ParticleClass.h": ("Particle instance.", "粒子实例。"),
    "ParticleTypeClass.h": ("Particle type.", "粒子类型。"),
    "ParticleSystemClass.h": ("Particle system instance.", "粒子系统实例。"),
    "ParticleSystemTypeClass.h": ("Particle system type.", "粒子系统类型。"),
    "OverlayClass.h": ("Overlay instance.", "覆盖物实例。"),
    "OverlayTypeClass.h": ("Overlay type.", "覆盖物类型。"),
    "TerrainClass.h": ("Terrain object instance.", "地形对象实例。"),
    "TerrainTypeClass.h": ("Terrain object type.", "地形对象类型。"),
    "TiberiumClass.h": ("Tiberium / ore type data.", "矿石类型数据。"),
    "SessionClass.h": ("Game session / MP state.", "游戏会话/联机状态。"),
    "CCINIClass.h": ("INI file reader.", "INI 读取器。"),
    "FileSystem.h": ("VFS / mix file access.", "VFS/MIX 文件访问。"),
    "MixFileClass.h": ("MIX archive.", "MIX 包。"),
    "VocClass.h": ("Sound effect entries.", "音效条目。"),
    "VoxClass.h": ("EVA voice entries.", "EVA 语音条目。"),
    "StringTable.h": ("CSF string table.", "CSF 字符串表。"),
    "Drawing.h": ("Drawing helpers.", "绘制辅助。"),
    "ConvertClass.h": ("Palette convert.", "色盘转换。"),
    "ColorScheme.h": ("House color schemes.", "阵营配色。"),
    "YRMath.h": ("Math helpers (Pi, atan2, …).", "数学辅助（Pi、atan2 等）。"),
    "Matrix3D.h": ("3D matrices.", "三维矩阵。"),
    "Facing.h": ("Facing / direction helpers.", "朝向辅助。"),
    "Memory.h": ("Game memory allocation.", "游戏内存分配。"),
    "EventClass.h": ("Game / network events.", "游戏/网络事件。"),
    "CommandClass.h": ("Hotkey command base.", "热键命令基类。"),
    "TriggerClass.h": ("Map trigger instance.", "地图触发器实例。"),
    "TriggerTypeClass.h": ("Map trigger type.", "地图触发器类型。"),
    "TActionClass.h": ("Trigger actions.", "触发动作。"),
    "TEventClass.h": ("Trigger events.", "触发事件。"),
    "TagClass.h": ("Object tag instance.", "对象标签实例。"),
    "TagTypeClass.h": ("Object tag type.", "对象标签类型。"),
    "AirstrikeClass.h": ("Airstrike state.", "空袭状态。"),
    "ParasiteClass.h": ("Parasite logic.", "寄生逻辑。"),
    "DriveLocomotionClass.h": ("Drive locomotor.", "地面驾驶运动方式。"),
    "WalkLocomotionClass.h": ("Walk locomotor.", "步行运动方式。"),
    "JumpjetLocomotionClass.h": ("Jumpjet locomotor.", "Jumpjet 运动方式。"),
    "HoverLocomotionClass.h": ("Hover locomotor.", "悬浮运动方式。"),
    "FlyLocomotionClass.h": ("Fly locomotor.", "飞行运动方式。"),
    "ShipLocomotionClass.h": ("Ship locomotor.", "舰船运动方式。"),
    "TeleportLocomotionClass.h": ("Teleport locomotor.", "超时空传送运动方式。"),
    "TunnelLocomotionClass.h": ("Tunnel / subterranean locomotor.", "地下运动方式。"),
    "DropPodLocomotionClass.h": ("Drop-pod locomotor.", "空降舱运动方式。"),
    "RocketLocomotionClass.h": ("Rocket locomotor.", "火箭运动方式。"),
    "SideClass.h": ("Side (Allied/Soviet/Yuri).", "阵营（盟军/苏军/尤里）。"),
    "AircraftTrackerClass.h": ("Tracks airborne units.", "追踪空中单位。"),
    "DisplayClass.h": ("Display / tactical display base.", "显示/战术显示基类。"),
    "MouseClass.h": ("Mouse cursor logic.", "鼠标光标逻辑。"),
    "GameStrings.h": ("Named engine string constants.", "引擎字符串常量名。"),
    "GameClasses.h": ("Convenience includes for game classes.", "游戏类便捷包含。"),
    "Unsorted.h": ("Unsorted engine globals/helpers.", "未归类引擎全局/辅助。"),
    "Fundamentals.h": ("Fundamental constants/types.", "基础常量与类型。"),
    "Helpers/CompileTime.h": ("DEFINE_REFERENCE / pointer macros.", "DEFINE_REFERENCE/指针宏。"),
    "Helpers/Cast.h": ("abstract_cast helpers.", "abstract_cast 辅助。"),
    "Helpers/VTable.h": ("VTable utilities.", "虚表工具。"),
    "Helpers/Enumerators.h": ("Cell/object enumerators.", "格子/对象枚举器。"),
    "Helpers/Template.h": ("Template helpers.", "模板辅助。"),
    "Helpers/Macro.h": ("Misc helper macros.", "杂项辅助宏。"),
    "Helpers/String.h": ("String helpers.", "字符串辅助。"),
    "Helpers/Iterators.h": ("Iterator helpers.", "迭代器辅助。"),
    "Helpers/EnumFlags.h": ("Enum flag operators.", "枚举位标志运算符。"),
}

BANNER_MARK = "[YRpp]"


def guess_desc(stem: str) -> tuple[str, str]:
    en = f"YRpp header for {stem}."
    cn = f"{stem} 的 YRpp 头文件。"
    return en, cn


def make_banner(name: str, en: str, cn: str) -> str:
    return (
        f"/*\n"
        f" * {BANNER_MARK} {name}\n"
        f" * EN: {en}\n"
        f" * CN: {cn}\n"
        f" */\n"
    )


def has_yrpp_banner(text: str) -> bool:
    return BANNER_MARK in text[:800]


def insert_banner(text: str, banner: str) -> str:
    # Prefer right after #pragma once
    m = re.match(r"(\s*#pragma\s+once\s*\n)", text)
    if m:
        return text[: m.end()] + "\n" + banner + text[m.end() :]

    # Or after an initial /* ... */ block — replace if it's only a short title
    m2 = re.match(r"(\s*/\*.*?\*/\s*\n)", text, flags=re.S)
    if m2:
        old = m2.group(1)
        if BANNER_MARK in old:
            return text
        # Keep old comment, add banner after it
        return text[: m2.end()] + banner + text[m2.end() :]

    return banner + text


def process_file(path: Path, yrpp_root: Path, dry_run: bool) -> str:
    rel = path.relative_to(yrpp_root).as_posix()
    # Skip blitters flood
    if rel.startswith("Blitters/"):
        return "skip-blitter"

    text = path.read_text(encoding="utf-8", errors="replace")
    if has_yrpp_banner(text):
        return "exists"

    stem = path.stem
    en, cn = ATLAS.get(rel, guess_desc(stem))
    banner = make_banner(stem, en, cn)
    new_text = insert_banner(text, banner)

    if dry_run:
        return "would-update"
    path.write_text(new_text, encoding="utf-8", newline="\n")
    return "updated"


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument(
        "--root",
        type=Path,
        default=None,
        help="YRpp root (default: repo YRpp/)",
    )
    args = ap.parse_args()

    here = Path(__file__).resolve()
    if args.root:
        yrpp_root = args.root
    else:
        yrpp_root = None
        skill_dir = here.parents[1]  # .../skills/yrpp
        for parent in here.parents:
            candidate = parent / "YRpp"
            # On Windows, skills/yrpp matches "YRpp" by case — require a real header.
            if candidate.is_dir() and (candidate / "YRPPCore.h").is_file():
                if candidate.resolve() == skill_dir.resolve():
                    continue
                yrpp_root = candidate
                break
        if yrpp_root is None:
            raise SystemExit(f"YRpp root not found by walking parents of {here}")

    counts: dict[str, int] = {}
    for path in sorted(yrpp_root.rglob("*.h")):
        status = process_file(path, yrpp_root, args.dry_run)
        counts[status] = counts.get(status, 0) + 1

    mode = "DRY-RUN" if args.dry_run else "APPLY"
    print(f"[{mode}] root={yrpp_root}")
    for k, v in sorted(counts.items()):
        print(f"  {k}: {v}")


if __name__ == "__main__":
    main()
