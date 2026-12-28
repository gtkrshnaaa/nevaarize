---
id: 283
title: G014 - Wire baremetal arenaMark/Reset, add real ai.GELU (x87 exp), and extract HTML inner text in clawCrawlFile
type: feature
status: done
goal: G014
created_at: 2026-12-28T06:11:40+00:00
---

# Task 283: G014 (arenaMark/Reset, ai.GELU, claw inner text)

- [x] Add `aiGelu` stub to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`, add `mark == 0` guard to `arenaReset`, and upgrade `clawCrawlFile` to extract inner text between `>` and `<`.
- [x] Wire `baremetal.arenaMark()`, `baremetal.arenaReset(mark)`, and `ai.GELU(x)` in `core/src/aot_compiler.cpp` (`exprKind` `"text"`/`"tag"` -> `STRING`, `exprElemKind` `claw` -> `MAP`).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 39/39`, `regressions 6/6`, `typed 73/73`, `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`, runtime `arenaReclaimed: 1 1`, `gelu: 0.0 0.841191`, `claw: p hello`), commit & push `devv` + `main`.
