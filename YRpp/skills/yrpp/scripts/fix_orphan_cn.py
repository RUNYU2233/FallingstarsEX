# -*- coding: utf-8 -*-
"""Restore missing Chinese halves on orphan EN-only trailing-/ comments in YRpp/."""
from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4] / "YRpp"  # .../.agents/skills/yrpp/scripts -> repo
CJK = re.compile(r"[\u4e00-\u9fff]")
ORPHAN = re.compile(r"^(\s*)//(.+)/\s*$")

# Exact EN body (stripped, as captured between // and trailing /) -> CN
CN: dict[str, str] = {
    "Dive/crash flag on this aircraft — not the global Kamikaze tracker.":
        "本机俯冲/坠毁旗标——不是全局 Kamikaze 追踪器。",
    "Needs helipad/airport; independent of FlyBack.":
        "需要停机坪/机场；与 FlyBack 无关。",
    "Begin strike on target. vs ResetTarget (retarget mid-mission) / ClearTarget.":
        "对目标开始空袭。对比 ResetTarget（任务中重选）/ ClearTarget。",
    "XYWH. LTRBStruct is left/top/right/bottom edges.":
        "XYWH 矩形。LTRBStruct 是左/上/右/下边。",
    "Powered/online transition; pairs with GoOffline / WasOnline.":
        "上电/在线切换；与 GoOffline / WasOnline 成对。",
    "Clear after contents died/chrono'd — not UnloadBunker.":
        "内容物死亡/超时空后清空——不是 UnloadBunker。",
    "UndeploysInto / vehicle-building hybrid check — not “is a UnitType”.":
        "UndeploysInto / 车建一体判定——不是“是不是 UnitType”。",
    "Read* takes explicit default; Get* uses buffer/value as default (in-out).":
        "Read* 显式传默认值；Get* 用缓冲区/当前值作默认（出入参）。",
    "Current disc: 0=RA2 Allied, 1=RA2 Soviet, 2=YR.":
        "当前光盘：0=RA2 盟军，1=RA2 苏军，2=YR。",
    "Incremental hasher: feed via operator(), then Value() / operator int.":
        "增量哈希：用 operator() 喂入，再用 Value() / operator int 取结果。",
    "Create/attach disk-laser beam for this shot. Not TechnoClass::Fire.":
        "为本发射创建/挂接磁盘激光束。不是 TechnoClass::Fire。",
    "Apply Action to cell/object (cursor pipeline); DecideAction only picks the Action.":
        "把 Action 应用到格子/对象（光标管线）；DecideAction 只负责选出 Action。",
    "nSomeHeight = expanded list pixel height; Up/Down SHP for drop button.":
        "nSomeHeight=展开列表像素高度；Up/Down SHP 为下拉按钮图。",
    "Outgoing submit queue — AddEvent/OutList.Add.":
        "外发提交队列——AddEvent/OutList.Add。",
    "Queue/request build; StartProduction actually begins the current item.":
        "排队/请求建造；真正开造当前项用 StartProduction。",
    "CellHeight ≈ diagonal leptons / 2 / sin(60°) = 256 * sqrt(2/3).":
        "CellHeight ≈ 对角线 lepton / 2 / sin(60°) = 256 * sqrt(2/3)。",
    "cot(60°) * diagonal leptons / 2 ≈ tan(30°) * 362.03 * 0.5.":
        "cot(60°) * 对角线 lepton / 2 ≈ tan(30°) * 362.03 * 0.5。",
    "Trigger re-arm policy after fire (Volatile / Semi / Persistent).":
        "触发器开火后的再装填策略（Volatile / Semi / Persistent）。",
    "Global CD-drive scan result (layout mirrors CDDriveManagerClass).":
        "全局光驱扫描结果（布局镜像 CDDriveManagerClass）。",
    "Per letter A–Z: drive identity as int + 'A', or empty slot.":
        "按字母 A–Z：驱动器标识为 int+'A'，或空槽。",
    "Process-lifetime once. Init / Init_Clear are per-session.":
        "进程生命周期只跑一次。Init / Init_Clear 是每局/会话。",
    "Full frame path. Blit-only: DoBlit / UpdatePrimarySurface (same addr).":
        "完整帧路径。仅 blit：DoBlit / UpdatePrimarySurface（同地址）。",
    "Temporary wrapper so flag enums can participate in bitwise expressions.":
        "临时包装，让标志枚举能参与按位运算表达式。",
    "Register value. Stack/frame: GET_STACK / GET_BASE.":
        "取寄存器值。栈/帧用 GET_STACK / GET_BASE。",
    "Prefer LEA/REF over GET_STACK for non-pointers.":
        "非指针优先用 LEA/REF，而不是 GET_STACK。",
    "Pointers only — never Set on a stack/value object. Declare addresses on each class, not here.":
        "仅用于指针——勿对栈/值对象 Set。地址声明在各类上，不在此处。",
    "Prereq counters on gain; RegisterLoss is the death/loss mirror.":
        "获得时更新前置计数；RegisterLoss 是死亡/损失侧镜像。",
    "Sequence anim (prone/fire/…); not Techno/AnimClass::PlayAnim.":
        "序列动画（趴下/开火/…）；不是 Techno/AnimClass::PlayAnim。",
    "Sequence frame when standing / prone primary fire applies.":
        "站立/趴下主武器开火时使用的序列帧。",
    "Ordered to move. Is_Moving_Now / Is_Really_Moving_Now are stricter.":
        "已被下令移动。Is_Moving_Now / Is_Really_Moving_Now 更严格。",
    "Raw IPX address bytes. Session / packet code wraps higher-level use.":
        "原始 IPX 地址字节。Session/报文代码做更高层封装。",
    "Clear Next/Previous only — does NOT relink neighbors. Use Remove() to splice out.":
        "只清 Next/Previous——不重链邻居。要从链上摘除用 Remove()。",
    "Art/draw helper. MP progress numbers live on ProgressScreenClass.":
        "美术/绘制辅助。联机进度数值在 ProgressScreenClass。",
    "Owning foot; LinkedTo is the piggyback/link peer when used.":
        "所属 Foot；有 piggyback/链接时 LinkedTo 是对端。",
    "Core splash damage at coords. Not TechnoClass::Fire / ObjectClass::ReceiveDamage alone.":
        "在坐标做核心溅射伤害。不是单独的 TechnoClass::Fire / ObjectClass::ReceiveDamage。",
    "Nearby_Location / AI build eval — terrain/buildings/overlays/ramps in rect.":
        "Nearby_Location / AI 建造评估——矩形内地形/建筑/覆盖层/坡道。",
    "Firestorm obstacle along a line. vs FindFirstObstacle (cliff/wall).":
        "沿线火风暴障碍。对比 FindFirstObstacle（悬崖/墙）。",
    "Find / FindIndex share one EXE entry — returns control* or Mission index by cast.":
        "Find / FindIndex 共用同一 EXE 入口——按转型返回 control* 或 Mission 索引。",
    "Stash current + set temp mission/targets; restore with Mission_Revert.":
        "暂存当前并设临时任务/目标；用 Mission_Revert 恢复。",
    "Load/cached blob; forceShapeCache for SHP cache path.":
        "加载/缓存数据块；forceShapeCache 走 SHP 缓存路径。",
    "Same coords/cell as GetMapCoords/GetCell in practice; keep call sites consistent.":
        "实际与 GetMapCoords/GetCell 坐标/格子相同；调用点宜保持一致。",
    "Factory for instances; pair delete with game rules (see Memory.h / GameDelete).":
        "实例工厂；删除须按游戏规则配对（见 Memory.h / GameDelete）。",
    "Tiberium kind for ore/gem overlays; not Ore / OreValue.":
        "矿石/宝石覆盖层的矿种；不是 Ore / OreValue。",
    "Bake from map — not ReadPreview/ReadPCXPreview.":
        "从地图烘焙——不是 ReadPreview/ReadPCXPreview。",
    "Owns load-screen art/draw; this class owns MP progress numbers.":
        "LoadManager 管读档界面绘制；联机进度数值在本类。",
    "Like SendCommand but passes/returns AbstractClass* payload.":
        "类似 SendCommand，但传入/返回 AbstractClass* 载荷。",
    "Control: compress vs decompress mode.":
        "控制：压缩 vs 解压模式。",
    "Immediate fire at cell. vs ClickFire (UI/warning path first).":
        "对格子立即发射。对比 ClickFire（先走 UI/预警路径）。",
    "Full-surface blit — not CopyFrom/CopyFromPart.":
        "整面 blit——不是 CopyFrom/CopyFromPart。",
    "How to parse args (team/tag/waypoint/…).":
        "参数解析方式（小队/标签/路径点/…）。",
    "Encode CoordStruct → cell index (X/256 + 1000*(Y/256)).":
        "把 CoordStruct 编码为格子索引（X/256 + 1000*(Y/256)）。",
    "Ready-to-cloak check; pair with ShouldNotBeCloaked (force-uncloak / blocked).":
        "可否隐身检查；与 ShouldNotBeCloaked（强制显形/被阻挡）成对。",
    "Actually fires; check GetFireError first. Not the same as ReceiveDamage/Detonate.":
        "真正开火；先查 GetFireError。不同于 ReceiveDamage/Detonate。",
    "Transfers ownership (house counters/UI); not a plain Owner= write.":
        "转移所属（阵营计数/UI）；不是单纯写 Owner=。",
    "Deployed-form weapon; vs GetTurretWeapon / GetWeapon(slot).":
        "部署形态武器；对比 GetTurretWeapon / GetWeapon(槽)。",
    "Full release (cleanup + notify). vs JustLetGo (lighter) / Detach (pointer only).":
        "完整释放（清理+通知）。对比 JustLetGo（更轻）/ Detach（仅指针）。",
    "Spread queue vs growth queue — distinct timers/nodes.":
        "扩散队列 vs 生长队列——定时器/节点不同。",
    "Finished while still armed; Expired also true when Stop/Pause.":
        "仍在计时且已结束；Stop/Pause 时 Expired 也会为真。",
    "State1/State2 bit pairs; StartTimer** set the matching transition.":
        "State1/State2 位对；StartTimer** 启动对应过渡。",
    "Progress 0..1. Finished check: IsTimerFinished / SetToDone.":
        "进度 0..1。结束判断：IsTimerFinished / SetToDone。",
    "Modal dialog open/close. FocusOnWindow does not begin a dialog.":
        "模态对话框开/关。FocusOnWindow 不会开始对话框。",
    "Crash/ram decision vs target (not pathfinding).":
        "相对目标的撞击/冲撞判定（不是寻路）。",
    "Tactical map update/draw; cleared behind full-screen dialogs.":
        "战术地图更新/绘制；全屏对话框背后会清除。",
    "Mouse-move elementID hotspots (ACB / tabs / repair-sell). Do not include this file.":
        "鼠标移动 elementID 热点（ACB/页签/修理-出售）。不要包含本文件。",
    "2D/UI sound (pan+volume); not positional. n = VocClass::Array index.":
        "2D/UI 音效（声道+音量）；非定位。n = VocClass::Array 索引。",
    "World-positioned SFX at coords. vs PlayGlobal / PlayIndexAtPos.":
        "在坐标播放世界定位音效。对比 PlayGlobal / PlayIndexAtPos。",
    "Positional EVA (3D). Not the UI/sidebar Play/PlayIndex path.":
        "定位 EVA（3D）。不是 UI/侧栏的 Play/PlayIndex 路径。",
    "Virtuals are on ILocomotion / IPiggyback; this header exposes layout.":
        "虚函数在 ILocomotion / IPiggyback；本头文件暴露布局。",
    "Mag-beam draw path. Sonic/laser use Draw_NonMagnetic.":
        "磁能束绘制路径。音波/激光用 Draw_NonMagnetic。",
    "Visibility. Capture/Release owns the OS/software mouse.":
        "可见性。Capture/Release 管 OS/软件鼠标所有权。",
}

MAX_SAME_LINE = 110  # soft; longer -> two-line


def fix_file(path: Path) -> list[tuple[int, str]]:
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines(keepends=True)
    changed: list[tuple[int, str]] = []
    i = 0
    while i < len(lines):
        raw = lines[i]
        # strip keepends for match
        line = raw.rstrip("\r\n")
        nl = raw[len(line) :]
        m = ORPHAN.match(line)
        if not m or CJK.search(m.group(2)):
            i += 1
            continue
        indent, body = m.group(1), m.group(2).strip()
        # next line already has CN?
        next_ok = False
        if i + 1 < len(lines):
            nxt = lines[i + 1].rstrip("\r\n")
            if re.match(r"^\s*//", nxt) and CJK.search(nxt):
                next_ok = True
        if next_ok:
            i += 1
            continue
        cn = CN.get(body)
        if cn is None:
            # try normalize curly quotes / dashes
            for k, v in CN.items():
                if k.replace("—", "-").replace("–", "-").replace("“", '"').replace("”", '"') == \
                   body.replace("—", "-").replace("–", "-").replace("“", '"').replace("”", '"'):
                    cn = v
                    break
        if cn is None:
            raise SystemExit(f"No CN mapping for {path.relative_to(ROOT)}:{i+1}: {body!r}")

        same = f"{indent}// {body} / {cn}"
        if len(same) <= MAX_SAME_LINE:
            lines[i] = same + nl
            changed.append((i + 1, "same-line"))
        else:
            lines[i] = f"{indent}// {body} /" + nl
            # insert CN line after
            lines.insert(i + 1, f"{indent}// {cn}" + nl)
            changed.append((i + 1, "two-line"))
            i += 1  # skip inserted
        i += 1

    if changed:
        path.write_text("".join(lines), encoding="utf-8", newline="")
    return changed


def main() -> None:
    total = 0
    per_file: list[tuple[str, int]] = []
    for p in sorted(ROOT.rglob("*")):
        if not p.is_file() or "Blitters" in p.parts:
            continue
        if p.suffix.lower() not in {".h", ".hpp", ".cpp", ".c", ".hxx"}:
            continue
        ch = fix_file(p)
        if ch:
            total += len(ch)
            per_file.append((str(p.relative_to(ROOT)), len(ch)))
            for ln, how in ch:
                print(f"  {p.relative_to(ROOT)}:{ln} ({how})")
    print(f"\nFixed {total} orphans in {len(per_file)} files")
    for f, n in per_file:
        print(f"  {n:3d}  {f}")


if __name__ == "__main__":
    main()
