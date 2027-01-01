---
id: 274
title: G011 Wave S - Freestanding ai stdlib (tensors, activations, losses, model DSL)
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:50:00+00:00
---

# Task 274: G011 Wave S (Freestanding AI Module)

- [x] Add freestanding `ai` runtime helpers (tensor SSE2 ops, activations, losses, reductions) to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Allow and wire `ai` stdlib module and tensor/model methods in `core/src/aot_compiler.cpp` (`stdlibAliases`, `IMPORT_STDLIB`, `checkNode`, `exprKind`, `exprElemKind`, `emitStdlibCall`).
- [x] Add Wave S test to `tests/aot/runAotTests.nva` (`34/34` PASS), verify `make release` 0 warnings, `AOT 34/34`, `regressions 6/6`, re-audit `examples/` (`1624/1628`, 4 remaining), commit & push `devv` + `main`.
