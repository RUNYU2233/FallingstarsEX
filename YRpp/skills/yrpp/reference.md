# YRpp ABI Reference (for AI)

## Includes

From Phobos or any Syringe DLL:

```cpp
#include <TechnoClass.h>
#include <MapClass.h>
```

Include path = YRpp root (via project props). Prefer the header that **owns** the API.

## Calling conventions

### JMP_THIS — `__thiscall`

Instance methods. `this` in `ECX`. Macro pops MSVC thiscall frame then jumps to absolute address in `gamemd.exe`.

```cpp
void Fire(CoordStruct p1, CoordStruct p2, DWORD zAdjust)
    { JMP_THIS(0x4C2A60); }
```

### JMP_STD

Static methods / free functions / non-thiscall. No `this` restore.

```cpp
static void __fastcall SomeStatic()
    { JMP_STD(0xXXXXXXX); }
```

When adding wrappers: **copy the style of neighboring methods in the same header**, then verify with RE if the file is inconsistent.

## Globals

```cpp
DEFINE_REFERENCE(DynamicVectorClass<UnitClass*>, Array, 0xA83DE8u);
DEFINE_REFERENCE(RulesClass*, Instance, 0x887568u); // example — always copy real address from header
```

- Use `UnitClass::Array` as a live container.  
- Do not take the address of a `DEFINE_REFERENCE` and treat it as heap you own.

## Virtuals

```cpp
virtual void Update() RX;     // stub; EXE vtable has real code
virtual int Size() const = 0;
```

- Declaration **order** = vtable order.  
- Never insert a new virtual in the middle.  
- C++-only non-virtual helpers (by-value `GetCoords()` wrappers) may exist **outside** the mirrored virtual block — keep that pattern.

## AbsID

```cpp
static const AbstractType AbsID = AbstractType::Unit;
```

Runtime: `pObj->WhatAmI()` / `abstract_cast<UnitClass*>(p)`.

## Layout helpers (YRPPCore.h)

- `DECLARE_PROPERTY` — union trick so members skip default construction.  
- `PROTECTED_PROPERTY` — padding / engine-private bytes.  
- `NOVTABLE` — no local vtable.  
- `R0` / `RX` / `RT(T)` — stub bodies only.

## Phobos Ext vs YRpp fields

| Situation | Action |
|-----------|--------|
| Field exists in EXE object | Declare/fix in **YRpp** |
| Field is mod-only | **Phobos** `ExtData` |
| Need to intercept EXE code | Phobos `DEFINE_HOOK` (not a YRpp change) |

## Safe change checklist

- [ ] Address from header or RE (not guessed)  
- [ ] Sizes/padding consistent with neighbors  
- [ ] Virtual block unchanged unless RE demands  
- [ ] New comments bilingual (`EN / CN`)  
- [ ] No gameplay logic in YRpp  
- [ ] Atlas updated if new file added  

## Addresses

Yuri’s Revenge 1.001 (YR) addresses ≠ Red Alert 2 1.006. This repo targets **YR**. Do not mix.
