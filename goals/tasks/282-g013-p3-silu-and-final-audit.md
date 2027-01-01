---
id: 282
title: G013 P3 - Real ai.SiLU (x87 exp), full verification gate, and honest G013 closure
type: feature
status: done
goal: G013
created_at: 2026-12-28T05:18:00+00:00
---

# Task 282: G013 P3 (ai.SiLU + Final Audit + Closure)

- [x] Add freestanding `aiSilu` (`x / (1 + exp(-x))` via x87 `f2xm1`/`fscale`) to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `ai.SiLU` in `core/src/aot_compiler.cpp` and verify `ai.SiLU([0.0, 1.0])` runtime parity (`AOT 0.0 0.731059 == JIT 0.0 0.731059`).
- [x] Run full verification gate inside Docker (`make release` 0 warnings, `AOT 39/39`, `regressions 6/6`, `typed 73/73`, `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`).
- [x] Update `goals/G013-production-aot-modern-stack.md` and `goals/INDEX.md`, commit & push `devv` + `main`, remove `nevaarize-build:local` + prune build cache.
