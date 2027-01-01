---
id: "010"
title: "Decompose monolithic jit.cpp into modular C++23 lowering units"
type: "refactor"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Refactor] Decompose monolithic jit.cpp into modular C++23 lowering units

## Description
Fulfill `SG-6` / Phase 3.1 of `docs/internals/testing-and-hardening-plan.md` by decomposing the ~14,200-line `core/src/jit.cpp` monolith into clean, cohesive, single-responsibility C++23 modules while keeping 100% zero external dependencies:
1. Extract runtime heap/GC/exception/trap support (`JITString`, `JITArray`, `JITMap`, `JITStruct`, `AsyncWorkerGCScope`, `jit_throw_from_runtime`) into `core/src/jit/jit_runtime.cpp` + shared internal header `core/include/jit_internal.hpp`.
2. Extract stdlib FFI bridges (math, time, string, csv, json, claw, io, ai, simd, http) into `core/src/jit/jit_stdlib_bridge.cpp`.
3. Extract expression lowering and static type analysis (`compileExpr`, `isStaticInt`, `isStaticFloat`, `compileCall`) into `core/src/jit/jit_expr.cpp`.
4. Extract statement and control-flow lowering (`compileStatement`, `compileAssignment`, `compileIf`, `compileWhile`, `compileFor`, `compileTryCatch`, `compileBreakOrContinue`, `compileReturn`) into `core/src/jit/jit_stmt.cpp`.
5. Keep compiler orchestration, standalone function lowering, REPL execution, and machine-code buffer management (`compile`, `execute`, `compileFuncDecl`, `compileUserCall`, `compileStandaloneFunction`) in `core/src/jit/jit_compiler.cpp` (or slim `core/src/jit.cpp`).
6. Update `Makefile` to compile all `core/src/jit/*.cpp` units across `release`, `debug`, `stress-gc`, `asan`, and `fuzz` targets with zero warnings (`-Wall -Wextra -Wpedantic`).

## Acceptance Criteria
- [x] `core/src/jit.cpp` monolith is decomposed into focused modules under `core/src/jit/` and `core/include/`
- [x] `Makefile` builds `release`, `debug`, `stress-gc`, `asan`, `fuzz-frontend`, and `fuzz-jit` cleanly with `-std=c++23 -Wall -Wextra -Wpedantic` and zero warnings
- [x] All `tests/runner.py` suites, `diff_runner.py`, and `examples/runExamples.sh` pass identically after decomposition

## Context / Notes
- Target files: `Makefile`, `core/include/jit.hpp`, `core/include/jit_internal.hpp`, `core/src/jit/*.cpp`
- Dependencies: `008`, `009`
