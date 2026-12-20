#!/usr/bin/env python3
"""
Strip low-value YRpp comments; keep banners and substantive notes.

Removes:
  - Section labels (Destructor / IPersist section / Foo 区段 …)
  - Mass `Unknown. / 未知。` on unknown_* fields
  - Restatement trailing comments (name ≈ comment, trivial glosses)

Keeps:
  - [YRpp] file banners
  - Comments that look like when/vs/pitfall/ownership guidance
  - Non-bilingual historical notes that already carry substance
"""
from __future__ import annotations

import argparse
import re
from pathlib import Path

# Full-line comments that are pure section chrome
SECTION_LINE = re.compile(
    r"^\s*//\s*"
    r"(?:"
    r"Destructor|Constructor|Properties|Property|Static|Array|"
    r"non-virtual|Non-virtual|forward declarations|Forward declarations|"
    r"IUnknown|IPersist|IPersistStream|INoticeSink|INoticeSource|"
    r"AbstractClass|ObjectClass|TechnoClass|FootClass|MissionClass|"
    r"RadioClass|FileClass|Helpers?|"
    r"CTOR\s*/\s*DTOR|Movies|Map Header|"
    r"[\w:]+ section"
    r")"
    r"\s*\.?"
    r"(?:\s*/\s*.*)?"
    r"\s*$",
    re.I,
)

UNKNOWN_TRAIL = re.compile(
    r"\s*//\s*Unknown(?:\s*\([^)]*\))?\.?\s*/\s*未知(?:（[^）]*）)?。?\s*$",
    re.I,
)
UNKNOWN_FULL = re.compile(
    r"^\s*//\s*Unknown(?:\s*\([^)]*\))?\.?\s*/\s*未知(?:（[^）]*）)?。?\s*$",
    re.I,
)

# Trailing bilingual comment
TRAIL_BI = re.compile(r"^(?P<code>.*?)(?P<ws>\s*)//\s*(?P<en>.+?)\s*/\s*(?P<cn>.+?)\s*$")

# Signals that a comment is worth keeping
KEEP_EN = re.compile(
    r"\b("
    r"when|after|before|prefer|instead|unlike|not the same|vs\.?|versus|"
    r"must|do not|don't|only if|call(?:ed|s|ing)?|trigger|desync|crash|"
    r"own(?:s|ed|ership)|lifetime|destroy|clears?|queues?|one-shot|"
    r"not\b|different from|as opposed|rather than|mutually|exclusive|"
    r"JMP|EXE|vtable|hook|RE\b|vanilla|Ares|Phobos|"
    r"null|nullptr|invalid|misuse|pitfall|careful|warning|FIXME|NOTE|"
    r"Construct|Unlimbo|Update|DrawAll|pair with|still not|do not assume"
    r")\b",
    re.I,
)
KEEP_CN = re.compile(
    r"(之后|之前|优先|不同于|不要|必须|否则|崩溃|不同步|所有权|生命周期|"
    r"触发|调用时|仅当|而不是|区别|易混|注意|坑|原版|虚表)"
)

# EN side is basically restating an identifier
TRIVIAL_EN = re.compile(
    r"^(?:"
    r"[\w:]+(?:\s+(?:field|index|flag|type|pointer|array|timer|coords?|value))?|"
    r"(?:The\s+)?[\w]+|"
    r"Unknown|"
    r"Padding|"
    r"Alignment padding|"
    r"Index in \w+(?:::\w+)?(?: array)?|"
    r"[\w]+ (?:sound|anim|timer|coords?|index|flag|count|radius|offset)\.?"
    r")\.?$",
    re.I,
)

# Very short CN that is just a noun gloss
TRIVIAL_CN = re.compile(
    r"^[\u4e00-\u9fffA-Za-z0-9_：:（）()、/\s]{1,12}。?$"
)


def member_name(code: str) -> str | None:
    # rough: last identifier before ; or {
    m = re.search(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:;|=|\{|\()", code)
    if not m:
        return None
    # Prefer the declarator near the end
    ids = re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\b", code.split("//")[0])
    skip = {
        "const",
        "static",
        "virtual",
        "public",
        "protected",
        "private",
        "unsigned",
        "signed",
        "bool",
        "int",
        "char",
        "short",
        "long",
        "float",
        "double",
        "void",
        "DWORD",
        "BYTE",
        "WORD",
        "TRUE",
        "FALSE",
        "nullptr",
        "override",
        "noexcept",
        "explicit",
        "class",
        "struct",
        "enum",
        "typename",
        "template",
        "return",
        "DEFINE_REFERENCE",
        "DEFINE_POINTER",
        "DECLARE_PROPERTY",
        "PROTECTED_PROPERTY",
        "ABSTRACTTYPE_ARRAY",
        "JMP_THIS",
        "JMP_STD",
        "R0",
        "RX",
        "RT",
    }
    ids = [i for i in ids if i not in skip and not i.startswith("0x")]
    return ids[-1] if ids else None


def is_substantive(en: str, cn: str) -> bool:
    """True if comment answers when / vs-sibling / pitfall (keep)."""
    return bool(KEEP_EN.search(en) or KEEP_CN.search(cn))


def is_restatement(code: str, en: str, cn: str) -> bool:
    # Default for bulk cleanup: drop unless substantive.
    # (File banners / EN: CN: blocks are handled elsewhere.)
    if is_substantive(en, cn):
        return False
    name = member_name(code)
    en_s = en.strip().rstrip(".")
    if name and en_s.lower() in {name.lower(), f"the {name.lower()}", f"{name.lower()} field"}:
        return True
    if name and en_s.lower().replace(" ", "") == name.lower():
        return True
    if TRIVIAL_EN.match(en_s) and (TRIVIAL_CN.match(cn.strip()) or len(cn.strip()) <= 16):
        return True
    cn_core = re.sub(r"[。．.\s]", "", cn)
    en_core = re.sub(r"[。．.\s]", "", en)
    if en_core and en_core == cn_core:
        return True
    if en_core and cn_core.startswith(en_core) and len(cn_core) <= len(en_core) + 4:
        return True
    # Gloss-only trailing bilingual without keep signals → noise
    return True


def refine_line(line: str, prev: str | None = None) -> str | None:
    """Return new line, or None to delete the line entirely."""
    stripped = line.strip()

    # Never touch banner / preprocessor
    if "[YRpp]" in line or stripped.startswith("#"):
        return line
    if stripped.startswith("*") and ("EN:" in line or "CN:" in line):
        return line

    # CN half of a split bilingual block (prev EN line ends with '/') — always keep.
    if (
        prev is not None
        and prev.rstrip().endswith("/")
        and re.match(r"^\s*//", line)
        and re.search(r"[\u4e00-\u9fff]", line)
    ):
        return line

    if SECTION_LINE.match(line) or UNKNOWN_FULL.match(line):
        return None

    # Full-line bilingual chrome only (require EN/CN separator pattern, not any '/')
    if re.match(r"^\s*//", line):
        m = re.match(r"^\s*//\s*(.+?)\s*/\s*(.+?)\s*$", line)
        if m and re.search(r"[\u4e00-\u9fff]", m.group(2)):
            if is_substantive(m.group(1), m.group(2)):
                return line
            if is_restatement("", m.group(1), m.group(2)):
                return None
            if TRIVIAL_EN.match(m.group(1).strip().rstrip(".")):
                return None

    # Trailing unknown
    if UNKNOWN_TRAIL.search(line):
        return UNKNOWN_TRAIL.sub("", line).rstrip()

    m = TRAIL_BI.match(line)
    if m and re.search(r"[\u4e00-\u9fff]", m.group("cn")):
        code, en, cn = m.group("code"), m.group("en"), m.group("cn")
        if is_restatement(code, en, cn):
            return code.rstrip()
        return line

    return line


def refine_file(path: Path, dry_run: bool) -> tuple[int, int]:
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    out: list[str] = []
    removed = 0
    stripped_trail = 0
    prev: str | None = None
    for ln in lines:
        new = refine_line(ln, prev)
        if new is None:
            removed += 1
            # do not advance prev for deleted chrome? use original for split detection
            prev = ln
            continue
        if new != ln:
            stripped_trail += 1
        out.append(new)
        prev = new
    new_text = "\n".join(out)
    if text.endswith("\n"):
        new_text += "\n"
    if not dry_run and new_text != text:
        path.write_text(new_text, encoding="utf-8")
    return removed, stripped_trail


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", type=Path, default=Path("YRpp"))
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    root = args.root
    if not (root / "YRPPCore.h").is_file():
        raise SystemExit(f"Not a YRpp root: {root}")

    total_rm = total_st = files = 0
    for path in sorted(root.rglob("*.h")):
        if "Blitters" in path.parts:
            continue
        rm, st = refine_file(path, args.dry_run)
        if rm or st:
            files += 1
            total_rm += rm
            total_st += st
            print(f"{path.relative_to(root).as_posix():40s}  del_lines={rm:3d}  strip_trail={st:3d}")

    print(
        f"{'[dry-run] ' if args.dry_run else ''}"
        f"files_changed={files}  full_lines_removed={total_rm}  trails_stripped={total_st}"
    )


if __name__ == "__main__":
    main()
