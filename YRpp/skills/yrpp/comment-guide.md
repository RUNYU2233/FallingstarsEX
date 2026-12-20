# YRpp Comment Guide

**Fewer, sharper comments.** Noise burns model context. Most members/methods need **no** comment.

When you *do* add or rewrite a comment in this fork: keep it **bilingual** (`EN / 中文`).

---

## Where the skill lives (for humans)

Repo path (not inside `YRpp/` itself):

```
.agents/skills/yrpp/
  README.md          ← start here
  SKILL.md           ← AI handbook
  atlas.md           ← per-header one-liners
  reference.md       ← macros / ABI
  comment-guide.md   ← this file
  scripts/
```

In Cursor: ask “用 yrpp skill …” or open that folder. The skill teaches **how to use YRpp**, not a second copy of every header.

---

## What a useful comment is (for models & humans)

Prefer comments that answer:

1. **When** should I call / read this? (lifecycle, mission phase, before/after another API)
2. **How is it different** from the near twin? (`Explode` vs `Detonate`, `MoveTo` vs `QueueNavigationList`, `Type` vs instance, …)
3. **What breaks** if I get it wrong? (ownership, must match slot, desync, one-shot)

Do **not** write comments that only restate the identifier or C++ type.

| Worth a comment | Skip |
|-----------------|------|
| Confusable API pair / triad | Obvious names (`Health`, `ID`, `ArrayIndex`) |
| Non-obvious call timing | Trivial getters that wrap one field |
| Ownership / lifetime / side effects | Restating “is a pointer to X” |
| Coupling (“must match WeaponSlot”) | Padding `align_*` / unused stubs |
| Proven RE pitfall | Every `unknown_*` as “Unknown” spam |

`unknown_*`: leave unmarked, or one honest note if the *slot* is easy to misuse — never invent meaning.

---

## Formats (when commenting)

### File banner (Tier A — keep; cheap orientation)

```cpp
/*
 * [YRpp] EBolt
 * EN: Electric bolt visual arcs for IsElectricBolt weapons.
 * CN: IsElectricBolt 武器使用的磁能电弧视觉对象。
 */
```

### Disambiguation one-liner (preferred)

```cpp
// Use after Construct; coords from current location. Prefer over Detonate when destroy flag matters. /
// Construct 之后用；坐标取当前位置。需要 destroy 标志时优先于 Detonate。
void Explode(bool destroy = false)
	{ JMP_THIS(0x468D80); }

// Detonate at an explicit cell/coord (map triggers / forced blow). Not the same as Explode(). /
// 在指定坐标引爆（地图触发/强制爆炸）。与 Explode() 不同。
void Detonate(const CoordStruct& coords)
	{ JMP_THIS(0x4690B0); }
```

Pattern: `// <when / vs-sibling / pitfall>. / <中文。>`

### Block (rare — only for multi-API relationships)

```cpp
// EN: Fire creates the bolt; DrawAll advances Lifetime. Do not re-Fire each frame for a “frozen” bolt.
// CN: Fire 创建电弧；DrawAll 推进 Lifetime。若要“冻结”电弧，不要每帧重新 Fire。
```

---

## Anti-patterns (this fork learned the hard way)

- **Mass-annotating** every property (“is the speed field”) — looks complete, helps little, wastes tokens.
- **Section labels** as docs: `// Destructor. / 析构。` — delete or never add.
- **Coverage metrics** that reward comment *count* — wrong objective. Prefer “confusable APIs documented.”
- English-only when adding *new* comments (project still wants EN+CN when you comment).

---

## Workflow for agents

1. Read `atlas.md` for the header’s role.  
2. Keep / fix the **file banner** only.  
3. Comment **only** confusable or timing-sensitive APIs/fields.  
4. If a area is already buried in restatement comments: prefer **editing/removing noise** over adding more when the user asks for cleanup.  
5. Report: which pairs you disambiguated; do **not** report “commented N members” as success.

---

## Bulk banners / refine

```bash
python .agents/skills/yrpp/scripts/add_file_banners.py
# Strip section labels / Unknown spam / gloss-only trails (keeps when/vs notes)
python .agents/skills/yrpp/scripts/refine_comments.py --root YRpp --dry-run
python .agents/skills/yrpp/scripts/refine_comments.py --root YRpp
```

Prefer **same-line** `// EN. / 中文。`. Split `// EN. /` + next-line CN is fragile under refine.

Banners ≠ member docs. `measure_comments.py` is density only — **do not chase it**.

---

## Examples

**Good — when + vs sibling**

```cpp
// Homing check via Type->ROT; not “has a target”. / 靠 Type->ROT 判断制导；不是“有没有目标”。
bool IsHoming() const { return this->Type->ROT > 0; }
```

**Bad — restates the name**

```cpp
int Speed; // Speed. / 速度。
```

**Bad — hallucinated RE**

```cpp
int unknown_1C; // Spark count per frame. / 每帧火花数。
```
