#!/usr/bin/env python3
"""Check Syringe hook (.syhks00) overlaps between two or more DLLs.

Syringe 的钩子段每条 16 字节对齐：
    +0x0  DWORD  address    (gamemd.exe 中的 VA)
    +0x4  DWORD  size       (被覆盖的字节数)
    +0x8  DWORD  hookName   (DLL 内字符串指针)
    +0xC  DWORD  padding

两个 DLL 覆盖区间相交（包括完全相同）都会被 Syringe 写成嵌套跳板，
运行时表现为注入崩溃或其中一方的钩子静默失效 —— 必须在构建期查出来。

Usage:
    python scripts/check_dll_hooks.py <a.dll> <b.dll> [more.dll ...]
    python scripts/check_dll_hooks.py --list <dll>

Exit code: 0 = no overlap, 1 = overlap found, 2 = bad input.
"""

import struct
import sys


def read_syhks(path):
    """Return [(address, size)] from every .syhks* section of a PE file."""
    with open(path, "rb") as f:
        data = f.read()

    if data[:2] != b"MZ":
        raise ValueError(f"{path}: not a PE file")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"{path}: bad PE signature")

    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    sec_base = pe + 24 + opt_size

    hooks = []
    for i in range(nsec):
        off = sec_base + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode("latin1", "replace")
        if not name.startswith(".syhks"):
            continue
        _vsize, _vaddr, rsize, raddr = struct.unpack_from("<IIII", data, off + 8)
        for j in range(rsize // 16):
            addr, size, _name_ptr, _pad = struct.unpack_from("<IIII", data, raddr + j * 16)
            # 只保留代码段内的真实钩子（过滤 keep-alive 空条目与重定位值）
            if 0x400000 <= addr < 0x900000 and 0 < size <= 0x40:
                hooks.append((addr, size))
    return hooks


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2

    if argv[1] == "--list":
        for path in argv[2:]:
            hooks = read_syhks(path)
            print(f"== {path}: {len(hooks)} hooks")
            for addr, size in sorted(hooks):
                print(f"   {addr:#010x}  size {size:<3} end {addr + size:#010x}")
        return 0

    dlls = []
    for path in argv[1:]:
        try:
            dlls.append((path, read_syhks(path)))
        except Exception as exc:  # noqa: BLE001 - report and continue
            print(f"[error] {exc}")
            return 2

    total_conflicts = 0
    for i in range(len(dlls)):
        for j in range(i + 1, len(dlls)):
            name_a, hooks_a = dlls[i]
            name_b, hooks_b = dlls[j]
            conflicts = []
            for addr_a, size_a in hooks_a:
                for addr_b, size_b in hooks_b:
                    if addr_a < addr_b + size_b and addr_b < addr_a + size_a:
                        conflicts.append((addr_a, size_a, addr_b, size_b))
            label = f"{name_a}  vs  {name_b}"
            if conflicts:
                total_conflicts += len(conflicts)
                print(f"[CONFLICT] {label}: {len(conflicts)}")
                for addr_a, size_a, addr_b, size_b in sorted(conflicts):
                    print(f"   A {addr_a:#010x}+{size_a}  overlaps  B {addr_b:#010x}+{size_b}")
            else:
                print(f"[ok] {label}: no overlap")

    print()
    print(f"hooks: " + ", ".join(f"{p}={len(h)}" for p, h in dlls))
    print("result:", "CONFLICT" if total_conflicts else "CLEAN")
    return 1 if total_conflicts else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
