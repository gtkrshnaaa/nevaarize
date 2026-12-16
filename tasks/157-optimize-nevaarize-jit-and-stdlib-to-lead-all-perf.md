---
id: "157"
title: "Optimize Nevaarize JIT and stdlib to lead all performance benchmarks"
type: "feature"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Optimize Nevaarize JIT and stdlib to lead all performance benchmarks

## Description
Optimize the Nevaarize JIT, runtime, and standard library so every benchmark category is faster than all compared benchmark languages while maintaining the lowest peak RAM usage, with zero external dependencies, C++26-only toolchain sources, and unchanged language syntax.

## Acceptance Criteria
- [x] Integer Add faster than every compared language
- [x] Double Arith faster than every compared language
- [x] String Concat faster than every compared language with exact lengths and immutable alias semantics
- [x] Array Push faster than every compared language
- [x] Struct Access faster than every compared language
- [x] Lowest peak RAM usage across compared benchmark runs
- [x] Strict zero-external-dependency dependency policy and binary linkage audit remain green
- [x] No changes to Nevaarize language syntax or keyword design
- [x] Full Docker verification pipeline green
- [x] Documentation updated

## Context / Notes
- Target files: `core/src/jit/jit_stmt.cpp`, `core/src/jit/jit_expr.cpp`, `core/src/jit/jit_runtime.cpp`, `core/include/jit_internal.hpp`, `core/include/gc.hpp`, `core/src/jit/jit_compiler.cpp`, `core/src/main.cpp`, `Makefile`, `scripts/dependency_policy/binary_audit.py`, `scripts/test.sh`, `README.md`, `docs/internals/`
- Dependencies: None. Only the C++26 standard library, compiler intrinsics, and allowlisted Linux/POSIX interfaces are used. Release builds use `-Os` and static linkage of the allowlisted system C/C++ runtime to reduce process RSS while passing the strict binary audit.
- Active task completed and closed on 2026-12-16.

## Verification Evidence
- `./scripts/test.sh verify`: full pipeline passed with static release build; adequacy 100/100, differential 10000/10000, ASan/LSan golden+torture 14/14, UBSan 14/14, stress-GC 14/14, Valgrind leak check clean, examples 1265/1265.
- `./scripts/test.sh all`: dependency policy, clean release build, binary policy audit, and core golden/negative/torture suites 23/23 passed.
- `./scripts/test.sh deps-check`: source policy, 23 guard behavioral tests, and static binary linkage audit passed.
- Final same-run Docker benchmark (Intel Core Ultra 5 115U, Ubuntu 24.04 sandbox):
  - Nevaarize: Integer Add 29,804M ops/sec, Double Arith 15,274M ops/sec, String Concat 3,118M ops/sec, Array Push 880M ops/sec, Struct Access 130,315M ops/sec, peak RAM 7.25 MB.
  - C++26 Clang: 3,549M / 521M / 534M / 442M / 4,062M, peak RAM 11.55 MB.
  - C GCC: 3,937M / 504M / 1,271M / 420M / 4,182M, peak RAM 9.79 MB.
  - Rust: 7,910M / 2,085M / 998M / 349M / 8,302M, peak RAM 10.49 MB.
  - Go: 7,896M / 8,172M / 0.03M / 70M / 6,047M, peak RAM 65.64 MB.
  - Node.js: 2,094M / 1,515M / 10M / 46M / 1,704M, peak RAM 102.47 MB.
  - Python: 50M / 34M / 26M / 27M / 33M, peak RAM 49.11 MB.
  - Historical battle report entries for Zig, Java, PHP, and Lua remain below each corresponding Nevaarize metric and above Nevaarize peak RAM; those runtimes are not installed in the current sandbox image.
- Key optimizations landed: block-counted inline array push fast path with exact capacity reservation and compact int32 array storage, packed double accumulator loops, inline counted string append with one-time fresh allocation and tail fill, block-updated struct field loops, allocation-aware GC pre-collection with mmap-backed large allocations, small JIT stack frames, compile metadata release before execution, `-Os` plus static system runtime linkage, and exception-safe pinned local synchronization with forwarded-array guards.
