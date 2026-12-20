---
name: yrpp
description: >
  Self-contained handbook for YRpp (Yuri's Revenge C++ ABI headers mirroring gamemd.exe).
  Use when reading/editing YRpp/, wrapping JMP_THIS/DEFINE_REFERENCE, bilingual commenting,
  locating vanilla classes/addresses, or teaching another AI how YRpp works from cold start.
  Trigger terms: YRpp, YR PP, gamemd, JMP_THIS, DEFINE_REFERENCE, Syringe headers, annotate YRpp.
---

# YRpp — AI Handbook (read this first)

**Audience:** any AI agent (Cursor / Claude / GPT / …) with no prior YRpp context.  
**Goal:** after reading this skill (and linked files in order), you can navigate YRpp, wrap APIs correctly, and add bilingual comments without rediscovering the engine each time.

## Mandatory reading order

1. This file (`SKILL.md`) — worldview + hard rules + workflows  
2. [atlas.md](atlas.md) — every header’s one-line EN/CN meaning  
3. [reference.md](reference.md) — macros, ABI, conventions  
4. [comment-guide.md](comment-guide.md) — how to write EN+CN comments  

Do **not** invent game addresses. Do **not** reorder class members or virtuals.

---

## 0. What YRpp is (one paragraph)

YRpp is a **C++ header mirror of `gamemd.exe` (Yuri’s Revenge)**. It is **not** the game’s source code. Classes match binary memory layouts; methods are usually empty thunks that `JMP` into the EXE at fixed addresses. Phobos / Ares / other Syringe DLLs `#include` these headers to call the engine and overlay types. Wrong layout or wrong address ⇒ crash or desync.

中文：YRpp 是尤里的复仇主程序的 **C++ 头文件镜像**，不是游戏源码。类布局对齐二进制；函数体多半是跳进 EXE 的桩。扩展 DLL 靠它调用引擎。布局或地址写错会崩溃/不同步。

---

## 1. Hard rules (never break)

| # | Rule |
|---|------|
| 1 | **Never invent addresses.** Use existing YRpp addresses, user-provided RE, or IDA/Ghidra. |
| 2 | **Never reorder / insert / remove data members** on mirrored game objects without RE. |
| 3 | **Never change virtual order, count, or signature** without RE (vtable ABI). |
| 4 | **Search `YRpp/` before guessing** from Phobos Ext alone. |
| 5 | **Gameplay logic belongs in Phobos `src/`**, not YRpp. YRpp = ABI + thin wrappers + comments. |
| 6 | **Comments are sparse**; when you add/edit them they are bilingual EN + 中文 (see comment-guide). |
| 7 | **`unknown_*` stays unknown** until RE proves meaning — mark as unknown in both languages. |

---

## 2. Mental model

```
gamemd.exe (real code + objects in memory)
       ↑ JMP_THIS / JMP_STD / DEFINE_REFERENCE
YRpp headers (names + layouts + addresses)
       ↑ #include
Phobos / other DLL (ExtData, DEFINE_HOOK, new logic)
```

- **Instance class** (`UnitClass`): one live unit on the map.  
- **Type class** (`UnitTypeClass`): `[MTNK]` rules data.  
- **`Class::Array`**: global `DynamicVectorClass` of instances.  
- **`AbsID` / `WhatAmI()`**: RTTI-like enum; use instead of C++ `dynamic_cast` on game objects.

---

## 3. Class hierarchy (core)

```
AbstractClass                    // base of almost everything
 └─ ObjectClass                  // selectable / drawable map objects
     ├─ TechnoClass              // armed / owned / buildable
     │   ├─ FootClass            // mobile technos
     │   │   ├─ InfantryClass
     │   │   ├─ UnitClass        // vehicles
     │   │   └─ AircraftClass
     │   └─ BuildingClass
     ├─ BulletClass
     ├─ AnimClass
     └─ …

AbstractTypeClass
 └─ ObjectTypeClass
     ├─ TechnoTypeClass
     │   ├─ InfantryTypeClass / UnitTypeClass
     │   ├─ AircraftTypeClass / BuildingTypeClass
     └─ BulletTypeClass / AnimTypeClass / WeaponTypeClass / …
```

Full per-file map → [atlas.md](atlas.md).

---

## 4. Macros you must recognize

| Macro | Meaning |
|-------|---------|
| `JMP_THIS(addr)` | Jump to EXE as `__thiscall` (`this` in ECX) |
| `JMP_STD(addr)` | Jump without thiscall frame (static / stdcall-style) |
| `DEFINE_REFERENCE(T, Name, addr)` | Typed alias to game memory (globals, arrays) |
| `DEFINE_POINTER(T, Name, addr)` | Typed pointer to game memory |
| `R0` / `RX` / `RT(T)` | Virtual **stubs only** (`return 0` / `{}`) — real body is in EXE vtable |
| `NOVTABLE` | Do not emit a local vtable; game owns it |
| `DECLARE_PROPERTY` / `PROTECTED_PROPERTY` | Layout helpers / padding |

Details → [reference.md](reference.md).

---

## 5. Workflows

### 5.1 Find an API

1. Open [atlas.md](atlas.md) → find the right header.  
2. Grep `YRpp/` for the name.  
3. If missing: RE first, then add a wrapper — **never fabricate `0x……`**.

### 5.2 Call from Phobos

```cpp
#include <TechnoClass.h>
pTechno->Update();
for (auto* p : *UnitClass::Array) { /* … */ }
```

Do not re-declare YRpp classes inside Phobos.

### 5.3 Add a newly RE’d method

```cpp
// Detonates the bullet at its current location. / 在当前位置引爆抛射体。
void Explode(bool destroy = true)
    { JMP_THIS(0xXXXXXXX); }  // address from RE only
```

Match neighbors’ `JMP_THIS` vs `JMP_STD`.

### 5.4 Commenting (sparse, bilingual when you comment)

Follow [comment-guide.md](comment-guide.md). Summary:

1. Keep the `[YRpp]` file banner.  
2. Comment **only** when timing or near-twin APIs can confuse — not every member.  
3. Prefer “when to use / vs sibling / pitfall” over restating the name.  
4. New comments: `// English. / 中文。`  
5. Bulk banners only: `python .agents/skills/yrpp/scripts/add_file_banners.py`  
6. Do **not** chase comment-count metrics.

### 5.5 YRpp vs Phobos

| Need | Place |
|------|--------|
| Fix/add vanilla layout, AbsID, Array, JMP wrapper | **YRpp** |
| INI tags, ExtData, Syringe hooks, new gameplay | **Phobos `src/`** |
| Hook conflict check | skill `check-hooks` |

---

## 6. Anti-patterns

- Inventing `JMP_THIS(0xDEADBEEF)`  
- Inserting a virtual “helper” in the middle of the vtable block  
- Copying Phobos `ExtData` fields into a YRpp class  
- Treating `unknown_18` as if the name were documentation  
- Assuming RA2 and YR addresses are identical  
- Commenting only in one language when adding new comments (this project standard is **both**)  
- Mass-annotating every field/method (“Speed. / 速度。”) — wastes context; see comment-guide  
- Treating comment *count* / `measure_comments.py` as a quality bar

---

## 7. What “done” looks like for commenting

| Tier | Scope | Standard |
|------|--------|----------|
| A | File banner on every non-Blitters `.h` | Short EN + CN role via atlas/script |
| B | Confusable APIs on hot headers | Sparse “when / vs sibling / pitfall” notes |
| C | Everywhere else | Comment only when touching a confusing API |

- **Maintain Tier A.**  
- Prefer **disambiguation quality** over coverage %. Existing low-value restatement comments may be trimmed when the user asks for cleanup.  
- **Blitters/** out of scope unless requested.

Hot headers for Tier B (when doing targeted work):  
`AbstractClass`, `ObjectClass`, `TechnoClass`, `TechnoTypeClass`, `FootClass`, `UnitClass`, `BuildingClass`, `InfantryClass`, `AircraftClass`, `BulletClass`, `BulletTypeClass`, `WeaponTypeClass`, `WarheadTypeClass`, `HouseClass`, `MapClass`, `CellClass`, `AnimClass`, `SpawnManagerClass`, `EBolt`, `RulesClass`, `ScenarioClass`, `Syringe.h`, `YRPPCore.h`.

---

## 8. Related skills

- `generate-ini-tag` — Phobos Ext INI properties  
- `check-hooks` — Syringe hook validation  
- `write-documentation` — Phobos user docs  

---

## 9. Cold-start checklist for another AI

Copy this and execute:

```
[ ] Read SKILL.md sections 0–6
[ ] Skim atlas.md for the class I need
[ ] Open that header under YRpp/
[ ] Confirm AbsID / Array / JMP style from neighbors
[ ] If commenting: comment-guide.md + bilingual form
[ ] If changing layout/virtuals: STOP and demand RE proof
[ ] If adding gameplay: do it in Phobos, not YRpp
```
