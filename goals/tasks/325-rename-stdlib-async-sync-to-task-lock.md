---
id: 325
title: Rename stdlib async to stdlib task and stdlib sync to stdlib lock across JIT, True AOT, interpreter, docs, tests, and Supremacy
type: refactor
status: done
goal: null
created_at: 2026-12-29T05:21:30Z
---

# Task 325: Rename stdlib async -> task and stdlib sync -> lock

- [x] Renamed `async` -> `task` and `sync` -> `lock` in `core/src/grammar_registry.cpp`, `jit_expr_part07.inc`, `jit_expr_part08.inc`, `evaluator_part03.inc`, `aot_compiler.cpp`.
- [x] Updated docs in `core/src/docs_modules.cpp` and `core/src/docs_platform.cpp`.
- [x] Updated `products/framework/supremacy/**/engine/lock.nva` (3 files) and all `tests/` fixtures importing `stdlib async` / `stdlib sync`.
- [x] Rebuilt `bin/nevaarize` (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`).
- [x] Verified `import stdlib task` and `import stdlib lock` in JIT (`JIT_LOCK=1,0`, `JIT_TASK_CHECK=0`) and True AOT (`33,420 bytes`, `AOT_LOCK=1,0 AOT_TASK=1,99`), confirmed old `async`/`sync` modules are rejected, and verified `docs task` / `docs lock`.
- [x] Committed (`closes task-325`) and pushed to `devv` and `main`.
