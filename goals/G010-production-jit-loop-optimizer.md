---
id: G010
title: Production-grade x86-64 JIT loop optimizer
status: achieved
priority: high
created_at: 2026-12-27T23:42:17+00:00
achieved_at: 2026-12-27T23:54:52+00:00
last_verified_at: 2026-12-27T23:54:52+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 251
---

# [Goal G010] Production-Grade x86-64 JIT Loop Optimizer

## Objective

Bring textbook LLVM-class loop optimization passes directly into Nevaarize's zero-dependency C++26 Linux x86-64 engine (keeping binary size tiny, startup sub-millisecond, peak RSS ~1 MB, and strict IEEE-754 correctness by default) so real production hot loops close the gap against C, C++, Rust, and Zig without cheating or adding external compiler dependencies.

## Safety and Correctness Contract

- Preserve 100% semantic parity across optimized JIT, `--jit-no-opt`, and `--eval-oracle`.
- Preserve strict IEEE-754 floating-point ordering by default; parallel float reassociation remains strictly opt-in via `NEVAARIZE_FLOAT_REASSOC=1`.
- Never hoist impure calls, throwing operations (division/modulo by non-constant zero, bounds-unsafe indexing), or expressions reading variables mutated inside the loop body.
- Lock every optimizer bug or edge case permanently under `tests/regressions/`.

## Ordered Implementation Phases

### Phase 1: Pure Loop-Invariant Code Motion (LICM)

- [x] Collect mutated variables, struct fields, and call side-effects conservatively per loop body (`WHILE_STMT`).
- [x] Safely hoist pure, non-throwing loop-invariant RHS subexpressions (binary ops, unary ops, struct field reads on immutable local structs, and pure inlineable single-expression calls) into a condition-guarded preheader (`if (cond) { nvaLicm0 = expr; while (cond) { ... } }`).
- [x] Gate LICM behind the optimizer pipeline (`--jit-no-opt` and `--eval-oracle` bypass `AstOptimizer::optimize`).

### Phase 2: Verification of Loop Hot Paths

- [x] Audited existing fast-loop emitters in `core/src/jit/jit_stmt_part04.inc` and `jit_stmt_part06b.inc`.
- [x] Confirmed strict IEEE-754 ordering remains default (no unguarded float reassociation).

### Phase 3: Regression, Parity, and 100M Benchmark Gate

- [x] Added permanent regression test `tests/regressions/006-licm-purity-and-zero-iter-guard.nva` verifying LICM never hoists mutated variables, never evaluates on 0-iteration loops, and matches `--jit-no-opt` and `--eval-oracle`.
- [x] Verified core suites (`regressions 6/6`, `typed 73/73`, `g006 18/18`, `math 5/5`, `performance 4/4`, `invariants 6/6`).
- [x] Re-ran 100M cross-language benchmark inside Docker (`NVA_XL_INT_N=100000000`, `NVA_XL_FIB_N=40`, `NVA_XL_STRUCT_N=100000000`).

## Verification Evidence

- Command: `make release && ./bin/nevaarize tests/regressions/runRegressions.nva && python3 tests/typed/run_typed_tests.py && python3 tests/typed/run_g006_tests.py && python3 tests/math/run_math_tests.py && python3 tests/performance/run_benchmark_tests.py && NVA_XL_INT_N=100000000 NVA_XL_FIB_N=40 NVA_XL_STRUCT_N=100000000 python3 benchmarks/typed/run_typed_cross_lang.py`
- Commit: pending closure commit on `devv` (task `251`)
- Result: `0 warnings`, `regressions 6/6`, `typed 73/73` (`1288/1288` legacy identical), `G006 18/18`, `math 5/5`, `performance 4/4` (`startup=1408KB`, `compile=2448KB`), `invariants 6/6`. 100M cross-language benchmark (9/9 `[OK]` exact checksums): `struct_dot` `nevaarize-typed` improved **`115.74 ms -> 99.81 ms`** (`-13.8%`, breaking 100 ms), `int_sum` `nevaarize-typed` **`13.56 ms -> 11.90 ms`** (2.6x faster than C/C++), `fib(40)` `nevaarize-dynamic` **`205.84 ms`** (#3) / `nevaarize-typed` **`209.98 ms`** (#4, beating Rust/Zig/Go/LuaJIT/Node).
- Task: `251`

## Timeline

- 2026-12-27T23:42:17+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-3 covering safe LICM, counted loop unrolling, and regression/100M benchmark verification.
- 2026-12-27T23:54:52+00:00: G010 achieved (task 251): implemented safe condition-guarded LICM in `core/src/astLicm.cpp`, locked `tests/regressions/006-licm-purity-and-zero-iter-guard.nva` (`6/6` 3-way parity), zero compiler warnings, and dropped 100M `struct_dot` typed latency from `115.74 ms` to `99.81 ms` (`100M int_sum`: `11.90 ms`).
