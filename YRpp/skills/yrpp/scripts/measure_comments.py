#!/usr/bin/env python3
"""Measure bilingual comment coverage in YRpp/ (excludes Blitters)."""
from __future__ import annotations

import argparse
import re
from pathlib import Path

SAME_LINE_BI = re.compile(r"//.*/\s*[\u4e00-\u9fff]")
CN_IN_COMMENT = re.compile(r"//.*[\u4e00-\u9fff]")
EN_BLOCK = re.compile(r"^\s*//\s*EN\s*:", re.I)
CN_BLOCK = re.compile(r"^\s*//\s*CN\s*:", re.I)
COMMENT = re.compile(r"^\s*//")
CN = re.compile(r"[\u4e00-\u9fff]")
DEAD = re.compile(
    r"^\s*//\s*(https?://|if\b|else\b|return\b|const\b|auto\b|template\b|"
    r"void\b|int\b|char\b|bool\b|while\b|for\b|switch\b|#|\{|\}|m_|p[A-Z]|"
    r"this->|JMP_|dynamic_cast|FACTORY\(|StagingBuffer|dataptr|intptr|bytes_left|"
    r"intcount|operator\(\)|CRC\s*=)"
)
SECTION = re.compile(
    r"^\s*//\s*(Destructor|Constructor|Properties|Property|AbstractClass|"
    r"ObjectClass|TechnoClass|FootClass|MissionClass|RadioClass|FileClass|"
    r"IPersist|IPersistStream|IUnknown|non-virtual|forward declarations|"
    r"Array|Static|CTOR / DTOR|Movies|Map Header)\s*$",
    re.I,
)
DIV = re.compile(r"^\s*//[=*\-]{3,}")


def is_skipped_en(line: str) -> bool:
    if DEAD.match(line) or line.lstrip().startswith("//\t"):
        return True
    if SECTION.match(line) or DIV.match(line):
        return True
    if line.strip() in ("//", "//---", "//..."):
        return True
    return False


def is_cn_bearing(line: str) -> bool:
    return bool(
        SAME_LINE_BI.search(line)
        or CN_IN_COMMENT.search(line)
        or EN_BLOCK.match(line)
        or CN_BLOCK.match(line)
    )


def is_bilingual_block_en(line: str, next_line: str | None) -> bool:
    """EN half of a split bilingual block (ends with '/' ; next line has CN)."""
    if not COMMENT.match(line) or CN.search(line):
        return False
    if not line.rstrip().endswith("/"):
        return False
    if next_line is None:
        return False
    return is_cn_bearing(next_line)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", type=Path, default=None)
    ap.add_argument("--min-cn", type=int, default=3)
    args = ap.parse_args()

    root = args.root
    if root is None:
        here = Path(__file__).resolve()
        for c in (here.parents[3] / "YRpp", Path.cwd() / "YRpp"):
            if (c / "YRPPCore.h").is_file():
                root = c
                break
        if root is None:
            raise SystemExit("YRpp root not found (need YRPPCore.h)")

    headers = sorted(p for p in root.rglob("*.h") if "Blitters" not in p.parts)

    deep = shallow = 0
    cn_total = en_active = 0
    shallow_list: list[tuple[int, int, str]] = []
    en_heavy: list[tuple[int, str]] = []

    trailing_bi = 0
    for path in headers:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        cn = 0
        en = 0
        trail = 0
        for i, ln in enumerate(lines):
            nxt = lines[i + 1] if i + 1 < len(lines) else None
            # Preferred form: any '//' line (full-line or trailing) with CJK ideographs.
            if "//" in ln and CN.search(ln):
                trail += 1
            if is_cn_bearing(ln) or is_bilingual_block_en(ln, nxt):
                cn += 1
                continue
            if COMMENT.match(ln):
                if CN.search(ln) or "[YRpp]" in ln:
                    continue
                if is_skipped_en(ln):
                    continue
                en += 1
        cn_total += cn
        en_active += en
        trailing_bi += trail
        rel = path.relative_to(root).as_posix()
        # Primary bar: trailing/full-line comments that contain Chinese ideographs.
        if trail >= args.min_cn:
            deep += 1
        else:
            shallow += 1
            shallow_list.append((trail, en, rel))
        if en >= 8:
            en_heavy.append((en, rel))

    print(f"root: {root}")
    print(f"headers (non-Blitters): {len(headers)}")
    print(f"deep (//+CJK>={args.min_cn}): {deep}")
    print(f"shallow (//+CJK<{args.min_cn}): {shallow}")
    print(f"lines with // and CJK: {trailing_bi}")
    print(f"CN-bearing comment lines (incl. EN:/CN: blocks): {cn_total}")
    print(f"active English-only doc comments: {en_active}")
    if shallow_list:
        print("--- shallow files (cn, en, path) ---")
        for cn, en, rel in sorted(shallow_list):
            print(f"{cn:3d}  {en:3d}  {rel}")
    if en_heavy:
        print("--- EN-heavy files (en>=8) ---")
        for en, rel in sorted(en_heavy, reverse=True)[:40]:
            print(f"{en:3d}  {rel}")


if __name__ == "__main__":
    main()
