---
id: "192"
title: "Optimize JIT call ABI and register save discipline"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Optimize JIT call ABI and register save discipline

## Description
Optimize JIT call ABI and register save discipline

## Acceptance Criteria
- [x] Call sites save and restore only live caller-saved registers
- [x] Call alignment padding is statically derived instead of push/pop rbx and dynamic and rsp
- [x] Standalone function prologue enforces depth and stack limits inline via TLS offsets
- [x] Return path decrements call depth inline without runtime exit call
- [x] Stack depth guard, golden/negative/torture suites, and verify-jit remain green

## Verification Evidence
- `compileUserCall` builds a live caller-saved list from `regInUse`, emits matching push/pop sequences, and adds 8-byte padding only when parity requires it.
- `compileStandaloneFunction` reads `jit_call_depth`, `jit_dynamic_max_depth`, and `jit_stack_limit_low` TLS slots inline and calls `jit_call_depth_overflow` only on the cold overflow branch.
- `compileStatement` return path decrements the TLS call depth inline.
- `bench_verified.nva` Call Recursion improved from ~70M to ~99.8M calls/sec in the same sandbox (checksum=338250).
- `NEVAARIZE_GC_VERIFY=1` golden/negative/torture passed 25/25; `08_stack_depth_guard.nva` failed closed with Maximum call stack depth exceeded; `--verify-jit tests/golden/06_control_flow_and_exceptions.nva` passed.

## Context / Notes
- Target files: core/include/jit_internal.hpp, core/src/jit/jit_compiler.cpp, core/src/jit/jit_runtime.cpp, core/src/jit/jit_stmt.cpp
- Dependencies: None
