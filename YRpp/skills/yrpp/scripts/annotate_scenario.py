#!/usr/bin/env python3
"""Add bilingual trailing comments to ScenarioClass.h."""
from __future__ import annotations

import re
from pathlib import Path

COMMENTS = {
    "char Name[40];": "Variable name. / 变量名。",
    "char Value;": "Variable value (byte). / 变量值（字节）。",
    "TintStruct Tint;": "RGB tint. / RGB 色调。",
    "int Ground;": "Ground lighting (ini*100+0.01). / 地面光照。",
    "int Level;": "Level lighting (ini*1000+0.01). / 高度光照。",
    "bool bit00 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit01 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit02 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit03 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool CTFMode : 1;": "Capture-the-flag mode base. / 夺旗模式基础。",
    "bool Inert : 1;": "Inert scenario flag. / 惰性关卡标志。",
    "bool TiberiumGrows : 1;": "Ore grows. / 矿石生长。",
    "bool TiberiumSpreads : 1;": "Ore spreads. / 矿石蔓延。",
    "bool MCVDeploy : 1;": "MCV can redeploy. / MCV 可重新部署。",
    "bool InitialVeteran : 1;": "Start veteran. / 初始精英。",
    "bool FixedAlliance : 1;": "Fixed alliances. / 固定联盟。",
    "bool HarvesterImmune : 1;": "Harvesters immune. / 矿车免疫。",
    "bool FogOfWar : 1;": "Fog of war enabled. / 战争迷雾开启。",
    "bool bit13 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool TiberiumExplosive : 1;": "Explosive ore. / 爆炸矿石。",
    "bool DestroyableBridges : 1;": "Bridges destroyable. / 桥梁可摧毁。",
    "bool Meteorites : 1;": "Meteorites enabled. / 陨石开启。",
    "bool IonStorms : 1;": "Ion/lightning storms. / 离子/闪电风暴。",
    "bool Visceroids : 1;": "Visceroids enabled. / 内脏怪开启。",
    "bool bit19 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit20 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit21 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit22 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit23 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit24 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit25 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit26 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit27 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit28 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit29 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit30 : 1;": "Unknown flag bit. / 未知标志位。",
    "bool bit31 : 1;": "Unknown flag bit. / 未知标志位。",
    "ScenarioFlags SpecialFlags;": "Special scenario flags. / 特殊关卡标志。",
    "char NextScenario [0x104];": "Next scenario filename. / 下一关文件名。",
    "char AltNextScenario [0x104];": "Alternate next scenario. / 备选下一关。",
    "int HomeCell; //CellStruct?": "Home cell (packed?). / 出生格（可能打包）。",
    "int AltHomeCell; //CellStruct?": "Alt home cell. / 备选出生格。",
    "int UniqueID; //defaults to 1,000,000 - random salt for this game's communications": "Comms salt (default 1e6). / 通信盐值（默认 100 万）。",
    "Randomizer Random; //218": "Scenario RNG. / 关卡随机数。",
    "DWORD Difficulty1;": "Difficulty value 1. / 难度值 1。",
    "DWORD Difficulty2; // 2 - Difficulty1": "Difficulty value 2 (=2-Diff1). / 难度值 2。",
    "CDTimerClass ElapsedTimer;": "Elapsed mission timer. / 任务经过计时。",
    "CDTimerClass PauseTimer;": "Pause accumulation timer. / 暂停累计计时。",
    "DWORD unknown_62C;": "Unknown. / 未知。",
    "bool IsGamePaused;": "Game currently paused. / 游戏是否暂停。",
    "CellStruct Waypoints [702];": "Map waypoints [0..701]. / 地图路径点。",
    "int StartX;": "Map start X. / 地图起点 X。",
    "int StartY;": "Map start Y. / 地图起点 Y。",
    "int Width;": "Map width in cells. / 地图宽度（格）。",
    "int Height;": "Map height in cells. / 地图高度（格）。",
    "int NumberStartingPoints;": "Number of start points. / 出生点数量。",
    "Point2D StartingPoints [0x8];": "Starting point coords. / 出生点坐标。",
    "int HouseIndices [0x10]; // starting position => HouseClass::Array.GetItem(#)": "Start slot -> house index. / 出生槽到阵营索引。",
    "CellStruct HouseHomeCells [0x8];": "Per-house home cells. / 各方出生格。",
    "bool TeamsPresent;": "Map has teams. / 地图含小队。",
    "int NumCoopHumanStartSpots;": "Co-op human start spots. / 合作人类出生点。",
    "CDTimerClass MissionTimer;": "Mission countdown timer. / 任务倒计时。",
    "wchar_t * MissionTimerTextCSF;": "Mission timer CSF text. / 任务计时 CSF 文本。",
    "char MissionTimerText [32];": "Mission timer plain text. / 任务计时纯文本。",
    "CDTimerClass ShroudRegrowTimer;": "Shroud regrow timer. / 黑幕再生计时。",
    "CDTimerClass FogTimer;": "Fog timer. / 迷雾计时。",
    "CDTimerClass IceTimer;": "Ice growth timer. / 冰层生长计时。",
    "CDTimerClass unknown_timer_123c;": "Unknown timer. / 未知计时器。",
    "CDTimerClass AmbientTimer;": "Ambient light change timer. / 环境光变化计时。",
    "int TechLevel;": "Scenario tech level. / 关卡科技等级。",
    "TheaterType Theater;": "Theater / tileset. / 剧场/图块集。",
    "char FileName [0x104];": "Scenario file name. / 关卡文件名。",
    "wchar_t Name [0x2D];": "Scenario display name. / 关卡显示名。",
    "char UIName [0x20];": "UI name key. / UI 名称键。",
    "wchar_t UINameLoaded [0x2D];": "Resolved UI name. / 已解析 UI 名。",
    "const char* Intro; //Movie name": "Intro movie name. / 开场影片名。",
    "const char* Brief;": "Briefing movie. / 简报影片。",
    "const char* Win;": "Victory movie. / 胜利影片。",
    "const char* Lose;": "Defeat movie. / 失败影片。",
    "const char* Action;": "Action movie. / 行动影片。",
    "const char* PostScore;": "Post-score movie. / 计分后影片。",
    "const char* PreMapSelect;": "Pre map-select movie. / 选图前影片。",
    "wchar_t Briefing [0x400];": "Briefing body text. / 简报正文。",
    "char BriefingCSF [0x20];": "Briefing CSF label. / 简报 CSF 标签。",
    "int ThemeIndex;": "Theme music index. / 主题音乐索引。",
    "int HumanPlayerHouseTypeIndex;": "Human house type index. / 人类国家类型索引。",
    "double CarryOverMoney;": "Carry-over money factor. / 资金结转系数。",
    "int CarryOverCap;": "Carry-over money cap. / 资金结转上限。",
    "int Percent;": "Scenario percent helper. / 关卡百分比辅助。",
    "Variable GlobalVariables [50];": "Global map variables. / 全局地图变量。",
    "Variable LocalVariables [100];": "Local map variables. / 局部地图变量。",
    "CellStruct View1;": "Camera view bookmark 1. / 镜头书签 1。",
    "CellStruct View2;": "Camera view bookmark 2. / 镜头书签 2。",
    "CellStruct View3;": "Camera view bookmark 3. / 镜头书签 3。",
    "CellStruct View4;": "Camera view bookmark 4. / 镜头书签 4。",
    "DWORD unknown_34A0;": "Unknown. / 未知。",
    "bool FreeRadar; //34A4": "Free radar enabled. / 免费雷达。",
    "bool TrainCrate;": "Train crate rules. / 火车箱子规则。",
    "bool TiberiumGrowthEnabled;": "Ore growth enabled. / 矿石生长开启。",
    "bool VeinGrowthEnabled;": "Vein growth enabled. / 藤蔓生长开启。",
    "bool IceGrowthEnabled; //34A8": "Ice growth enabled. / 冰层生长开启。",
    "bool BridgeDestroyed; // RA1 leftover, no logic attached": "RA1 leftover; no logic. / RA1 遗留，无逻辑。",
    "bool VariablesChanged; // global or local has been updated 34AA": "Globals/locals dirty. / 变量已更新。",
    "bool AmbientChanged; // ambient has been changed 34AB": "Ambient light dirty. / 环境光已改。",
    "bool EndOfGame; //34AC": "End-of-game flag. / 游戏结束标志。",
    "bool TimerInherit;": "Inherit mission timer. / 继承任务计时。",
    "bool SkipScore;": "Skip score screen. / 跳过计分屏。",
    "bool OneTimeOnly;": "One-time mission. / 一次性任务。",
    "bool SkipMapSelect;  //34B0": "Skip map select. / 跳过选图。",
    "bool TruckCrate;": "Truck crate rules. / 卡车箱子规则。",
    "bool FillSilos;": "Fill silos at start. / 开局填满筒仓。",
    "bool TiberiumDeathToVisceroid;": "Ore death -> visceroid. / 矿石死亡变内脏怪。",
    "bool IgnoreGlobalAITriggers; //34B4": "Ignore global AI triggers. / 忽略全局 AI 触发。",
    "bool unknown_bool_34B5;": "Unknown. / 未知。",
    "bool unknown_bool_34B6;": "Unknown. / 未知。",
    "bool unknown_bool_34B7;": "Unknown. / 未知。",
    "int PlayerSideIndex; //34B8": "Local player side index. / 本地玩家阵营索引。",
    "bool MultiplayerOnly; //34BC": "Multiplayer-only map. / 仅联机地图。",
    "bool IsRandom;": "Random map. / 随机地图。",
    "bool PickedUpAnyCrate;": "Any crate picked up. / 是否捡过箱子。",
    "CDTimerClass unknown_timer_34C0;": "Unknown timer. / 未知计时器。",
    "int CampaignIndex;": "Campaign index. / 战役索引。",
    "int StartingDropships;": "Starting dropship count. / 起始空降船数。",
    "TypeList<TechnoTypeClass*> AllowableUnits;": "Allowable dropship units. / 允许的空降单位。",
    "TypeList<int> AllowableUnitMaximums;": "Max counts per allowable unit. / 各允许单位上限。",
    "TypeList<int> DropshipUnitCounts;": "Current dropship unit counts. / 当前空降单位数量。",
    "int AmbientOriginal; // set at map creation": "Original ambient. / 原始环境光。",
    "int AmbientCurrent; // current ambient": "Current ambient. / 当前环境光。",
    "int AmbientTarget; // target ambient (while changing)": "Target ambient while fading. / 渐变目标环境光。",
    "LightingStruct NormalLighting;": "Normal lighting pack. / 常规光照包。",
    "int IonAmbient;": "Ion-storm ambient. / 离子风暴环境光。",
    "LightingStruct IonLighting;": "Ion-storm lighting. / 离子风暴光照。",
    "int NukeAmbient;": "Nuke flash ambient. / 核弹闪光环境光。",
    "LightingStruct NukeLighting;": "Nuke flash lighting. / 核弹闪光光照。",
    "int NukeAmbientChangeRate;": "Nuke ambient change rate. / 核弹环境光变化速率。",
    "int DominatorAmbient;": "Dominator ambient. / 心灵控制环境光。",
    "LightingStruct DominatorLighting;": "Dominator lighting. / 心灵控制光照。",
    "int DominatorAmbientChangeRate;": "Dominator ambient change rate. / 心灵控制环境光变化速率。",
    "DWORD unknown_3598;": "Unknown. / 未知。",
    "int InitTime;": "Init time value. / 初始化时间值。",
    "short Stage;": "Scenario stage. / 关卡阶段。",
    "bool UserInputLocked;": "User input locked. / 用户输入锁定。",
    "bool unknown_35A3;": "Unknown. / 未知。",
    "int ParTimeEasy;": "Par time (easy). / 标准时间（简单）。",
    "int ParTimeMedium;": "Par time (medium). / 标准时间（中等）。",
    "int ParTimeDifficult;": "Par time (hard). / 标准时间（困难）。",
    "char UnderParTitle [0x1F]; //35B0": "Under-par title. / 低于标准时间标题。",
    "char UnderParMessage [0x1F]; //35CF": "Under-par message. / 低于标准时间消息。",
    "char OverParTitle [0x1F]; //35EE": "Over-par title. / 超过标准时间标题。",
    "char OverParMessage [0x1F]; //360D": "Over-par message. / 超过标准时间消息。",
    "char LSLoadMessage [0x1F]; //362C": "Loading screen message. / 读档屏消息。",
    "char LSBrief [0x1F]; //364B": "Loading screen brief. / 读档屏简报。",
    "int LS640BriefLocX;": "640-brief X. / 640 简报 X。",
    "int LS640BriefLocY;": "640-brief Y. / 640 简报 Y。",
    "int LS800BriefLocX;": "800-brief X. / 800 简报 X。",
    "int LS800BriefLocY;": "800-brief Y. / 800 简报 Y。",
    "char LS640BkgdName [0x40];": "640 loading background. / 640 读档背景。",
    "char LS800BkgdName [0x40];": "800 loading background. / 800 读档背景。",
    "char LS800BkgdPal [0x40];": "800 loading palette. / 800 读档色盘。",
}


def main() -> None:
    path = Path("YRpp/ScenarioClass.h")
    out: list[str] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if "//" in line and not any(
            line.strip().startswith(k.split("//")[0].strip())
            for k in COMMENTS
            if "//" in k
        ):
            # already commented; still try exact key match for lines that include inline notes we want to upgrade
            stripped = line.strip()
            # If line already bilingual, keep
            if re.search(r"/\s*[\u4e00-\u9fff]", line):
                out.append(line)
                continue
            # Upgrade known keys that include trailing EN comments in the key itself
            matched = False
            for key, cmt in COMMENTS.items():
                key_code = key.split("//")[0].rstrip()
                if stripped.startswith(key_code) and not re.search(
                    r"/\s*[\u4e00-\u9fff]", line
                ):
                    # replace whole line trailing comment
                    code_part = line.split("//")[0].rstrip()
                    out.append(f"{code_part} // {cmt}")
                    matched = True
                    break
            if not matched:
                # upgrade simple EN-only trailing comments later; keep for now
                out.append(line)
            continue

        stripped = line.strip()
        if stripped in COMMENTS:
            out.append(f"{line} // {COMMENTS[stripped]}")
        else:
            # try keys that have // in them matching code prefix
            matched = False
            for key, cmt in COMMENTS.items():
                key_code = key.split("//")[0].rstrip()
                if stripped == key_code or stripped.startswith(key_code + " ") or stripped.startswith(key_code + "\t"):
                    code_part = line.split("//")[0].rstrip() if "//" in line else line
                    out.append(f"{code_part} // {cmt}")
                    matched = True
                    break
            if not matched:
                out.append(line)

    text = "\n".join(out) + "\n"
    method_comments = [
        (
            "static void __fastcall UpdateCellLighting()",
            "static void __fastcall UpdateCellLighting() // Refresh per-cell lighting. / 刷新每格光照。",
        ),
        (
            "static void __fastcall UpdateLighting()",
            "static void __fastcall UpdateLighting() // Refresh global lighting. / 刷新全局光照。",
        ),
        (
            "static void __fastcall UpdateHashPalLighting(int R, int G, int B, bool tint)",
            "static void __fastcall UpdateHashPalLighting(int R, int G, int B, bool tint) // Update hash palettes only. / 仅更新哈希色盘。",
        ),
        (
            "static void  __fastcall ScenarioLighting(int* r,int* g,int* b)",
            "static void  __fastcall ScenarioLighting(int* r,int* g,int* b) // Apply scenario lighting RGB. / 应用关卡光照 RGB。",
        ),
        (
            "static void __fastcall RecalcLighting(int R, int G, int B, bool tint)",
            "static void __fastcall RecalcLighting(int R, int G, int B, bool tint) // Full lighting recalc (+ cell). / 完整光照重算（含格子）。",
        ),
        (
            "static bool __fastcall SaveGame(const char* FileName, const wchar_t* Description, bool BarGraph = false)",
            "static bool __fastcall SaveGame(const char* FileName, const wchar_t* Description, bool BarGraph = false) // Save game to file. / 存档到文件。",
        ),
        (
            "static bool __fastcall LoadGame(const char* FileName)",
            "static bool __fastcall LoadGame(const char* FileName) // Load game from file. / 从文件读档。",
        ),
        (
            "static bool __fastcall StartScenario(const char* FileName, bool Briefing, int CampaignIndex)",
            "static bool __fastcall StartScenario(const char* FileName, bool Briefing, int CampaignIndex) // Start a scenario. / 开始一关。",
        ),
        (
            "static void __fastcall PauseGame()",
            "static void __fastcall PauseGame() // Pause the game. / 暂停游戏。",
        ),
        (
            "static void __fastcall ResumeGame()",
            "static void __fastcall ResumeGame() // Resume the game. / 恢复游戏。",
        ),
        (
            "static void __fastcall AssignHouses()",
            "static void __fastcall AssignHouses() // Assign houses for scenario start. / 开局分配各方。",
        ),
        (
            "void ReadStartPoints(INIClass& ini)",
            "void ReadStartPoints(INIClass& ini) // Read starting points from INI. / 从 INI 读取出生点。",
        ),
        (
            "bool IsDefinedWaypoint(int idx)",
            "bool IsDefinedWaypoint(int idx) // Waypoint index valid [0..701]. / 路径点索引是否有效。",
        ),
        (
            "CellStruct * GetWaypointCoords(CellStruct *dest, int idx)",
            "CellStruct * GetWaypointCoords(CellStruct *dest, int idx) // Write waypoint cell to dest. / 将路径点写入 dest。",
        ),
    ]
    for old, new in method_comments:
        if old in text and f"{old} //" not in text:
            text = text.replace(old, new, 1)

    # Instance refs
    text = text.replace(
        "DEFINE_REFERENCE(ScenarioClass*, Instance, 0xA8B230u)",
        "DEFINE_REFERENCE(ScenarioClass*, Instance, 0xA8B230u) // Global scenario singleton. / 全局关卡单例。",
        1,
    )

    path.write_text(text, encoding="utf-8")
    bi = sum(1 for ln in text.splitlines() if re.search(r"//.*/\s*[\u4e00-\u9fff]", ln))
    print(f"ScenarioClass bilingual lines: {bi}")


if __name__ == "__main__":
    main()
