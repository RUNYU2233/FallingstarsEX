# YRpp Skill — for any AI

**Location in this repo (easy to miss):** `.agents/skills/yrpp/`  
Not under `YRpp/` (that folder is the game ABI headers).

If you are an AI: start at [`SKILL.md`](SKILL.md), then `atlas.md` → `reference.md` → `comment-guide.md`.

## What this package is

A small handbook so agents understand **YRpp** (Yuri’s Revenge C++ ABI headers) without rediscovering the engine each session: hierarchy, macros, hard ABI rules, and **when** to comment.

It is **not** a substitute for reading the headers, and it does **not** mean “comment every line.”

## Human quick start

1. Open `.agents/skills/yrpp/README.md` (this file) or ask: 「用 yrpp skill …」  
2. For API questions: atlas → open the real header under `YRpp/`.  
3. Commenting: read [`comment-guide.md`](comment-guide.md) — **sparse**, prefer *when to use* and *vs similar API*.

## Layout

```
.agents/skills/yrpp/
  README.md           ← you are here
  SKILL.md            ← mandatory handbook
  atlas.md            ← every header one-liner
  reference.md        ← macros / ABI
  comment-guide.md    ← sparse bilingual comments
  scripts/
    add_file_banners.py
    measure_comments.py   ← density only; not a quality goal
```

## Commenting status / philosophy

| Keep | Avoid |
|------|--------|
| Tier A file banners | Restating obvious names |
| Notes on confusable / timing-sensitive APIs | Mass member spam for “coverage” |

**Refine workflow**

```bash
# Strip section labels / Unknown spam / gloss-only trails (keeps substantive when/vs notes)
python .agents/skills/yrpp/scripts/refine_comments.py --root YRpp
python .agents/skills/yrpp/scripts/refine_comments.py --root YRpp --dry-run
```

After strip: add sparse when/vs/pitfall comments only (see comment-guide). Do not chase line counts.
