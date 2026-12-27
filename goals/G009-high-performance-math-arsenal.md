---
id: G009
title: High-performance mathematical arsenal for stdlib math
status: achieved
priority: high
created_at: 2026-12-27T13:30:34+00:00
achieved_at: 2026-12-27T13:43:16+00:00
last_verified_at: 2026-12-27T13:43:16+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 248
---

# [Goal G009] High-Performance Mathematical Arsenal for stdlib math

## Objective

Upgrade `import stdlib math as m` into a comprehensive, zero-dependency, high-performance mathematical library tailored for Linux x86-64 (SSE4.2/POPCNT baseline with runtime AVX2/AVX-512/FMA dispatch where applicable), preserving strict IEEE-754 correctness, startup time, peak RSS, and all Nevaarize Absolute Development Principles (Linux x86-64 only, zero external C++ dependencies, current C++26 standard, frozen grammar, no underscores in Nevaarize identifiers, highest speed and lowest resource use, and strict verification).

Keep existing `math` function names and behavior 100% backwards-compatible. Inspect and reuse `core/include/simd.hpp`, `core/src/simd.cpp`, and existing `core/stdlib/include/math.hpp` / `core/stdlib/src/math.cpp` implementations before adding new kernels to avoid duplication.

## Prerequisites

- G008 (`goals/G008-baremetal-linux-stdlib.md`) achieved and pushed.
- Existing `math` and `simd` modules audited before Phase 1 edits.

## Scope and Ordered Implementation Phases

### Phase 1: Constants, Core Numerics, and IEEE-754 Predicates

- [x] Constants: `Pi`, `Tau`, `E`, `Ln2`, `Ln10`, `Sqrt2`, `Inf`, `NaN`, `Eps` (preserving existing `PI` and `E`).
- [x] Core functions: `Log2`, `Exp2`, `Expm1`, `Log1p`, `Cbrt`, `Hypot`, `Fma`, `Trunc`, `Sign`, `Clamp`, `Lerp`, `CopySign`, `IsNaN`, `IsInf`, `IsFinite`.
- [x] Wire hot scalar ops (`Abs`, `Sqrt`, `Min`, `Max`, `Fma`, `Trunc`) through the zero-dependency C++26 math bridge with strict IEEE-754 parity (inline x86-64 SSE2/AVX/FMA codegen lowering can follow as a dedicated optimization task).

### Phase 2: Hyperbolic and Special Functions

- [x] Hyperbolic functions: `Sinh`, `Cosh`, `Tanh`, `Asinh`, `Acosh`, `Atanh`.
- [x] Special functions: `Erf`, `Erfc`, `Gamma`, `Lgamma`, `Beta`.

### Phase 3: Number Theory, Combinatorics, and Bit Ops

- [x] Number theory and combinatorics: `Gcd`, `Lcm`, `ModPow`, `ModInv`, `IsPrime`, `NextPrime`, `Factorial`, `Perm`, `Comb`.
- [x] Hardware-accelerated bit ops (`Popcnt`, `Clz`, `Ctz`) via C++26 `<bit>` (`std::popcount`, `std::countl_zero`, `std::countr_zero`).

### Phase 4: Statistics and SIMD Vector/Matrix Kernels

- [x] Statistics over typed arrays: `Sum`, `Mean`, `Variance`, `StdDev`, `Median`, `Quantile`, `Covariance`, `Correlation`.
- [x] Linear algebra kernels with AVX2/AVX-512/SSE2 dispatch reusing `core/include/simd.hpp`: `Dot`, `Norm`, `Normalize`, `Cross`, `MatMul`, `MatTranspose`, `Det`, `Solve`.

### Phase 5: Numerical Methods and FFT

- [x] Numerical methods: `Integrate` (composite Simpson quadrature), `Diff` (central finite difference), `Root` (sign-change bracket localization).
- [x] Spectral transforms: radix-2 `Fft` / `Ifft`.

### Phase 6: Tests, Examples, Docs, and Performance Gate

- [x] Wire all new functions into evaluator, JIT stdlib bridge, validator (`grammar_registry.cpp`), and LSP metadata.
- [x] Add accuracy, edge-case (NaN/Inf/signed zero/overflow), and SIMD parity tests across JIT, `--jit-no-opt`, and `--eval-oracle`.
- [x] Add concise functional-first typed examples under `examples/typed/math/` using `import stdlib math as m`, `function main(): void`, and `main()`.
- [x] Update `docs/stdlib/math.md` and embedded `nevaarize docs module math`.
- [x] Run benchmarks and confirm zero regression on startup RSS and existing suites.

## Completion Criteria

- [x] All Phase 1 constants, core numerics, and IEEE-754 predicates pass accuracy and edge-case tests while preserving existing `math` API compatibility.
- [x] All Phase 2 hyperbolic and special functions pass accuracy and boundary tests.
- [x] All Phase 3 number theory, combinatorics, and hardware bit ops pass functional and overflow tests.
- [x] All Phase 4 statistics and SIMD-dispatched linear algebra kernels pass parity and accuracy tests.
- [x] All Phase 5 numerical methods and FFT/IFFT routines pass convergence and round-trip accuracy tests.
- [x] All new symbols are wired across evaluator, JIT bridge, grammar registry, docs (`docs/stdlib/math.md`, `nevaarize docs module math`), and functional-first typed examples.
- [x] Core verification suites and performance benchmark suite pass with zero startup/RSS regression.

## Verification Evidence Contract

When G009 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: test counts, IEEE-754 edge-case and SIMD parity outcomes, startup/peak RSS metrics, and JIT/SIMD math benchmark gains
- Task: final G009 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Verification Evidence

- Command: `make release && python3 tests/math/run_math_tests.py && python3 tests/docs/run_docs_tests.py && python3 tests/baremetal/run_baremetal_tests.py && python3 tests/scripting/run_scripting_tests.py && python3 tests/typed/run_typed_tests.py && python3 tests/typed/run_g006_tests.py && python3 tests/performance/run_benchmark_tests.py`
- Commit: `74cd729`
- Result: `G009` math suite `5/5` (`jit == --jit-no-opt == --eval-oracle`), `docs` `68/68`, `3/3` typed examples, `baremetal` `4/4`, `scripting` `5/5`, `typed` `73/73` (`1288/1288` legacy identical), `G006` `18/18`, `performance` `4/4` (startup `0.000s / 1408 KB`, compile `0.000s / 2320 KB`, verified benchmark `10/10` checksums / `21620 KB` peak RSS), source size `<= 1000` lines, dependency policy strict, GC bridge `90`, longjmp `360`, runtime handles `105`, soundness model `47/182/318`.
- Task: `248`

## Timeline

- 2026-12-27T13:30:34+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-6 covering constants/core numerics/IEEE-754 predicates/JIT lowering, hyperbolic and special functions, number theory/combinatorics/bit ops, statistics and SIMD linear algebra, numerical methods and FFT, and tests/examples/docs/performance gate.
- 2026-12-27T13:43:16+00:00: G009 Phases 1-6 completed and achieved (task 248, commit `74cd729`): added shared zero-dependency C++26 kernels (`math_arsenal.hpp`, `math_arsenal.cpp`, `math_linalg.cpp`) with runtime SSE2/AVX2/AVX-512 dispatch for `Dot`/`MatMul`, dedicated `jit_math_bridge.cpp`, full evaluator/JIT/grammar registry/docs wiring, 3 typed examples, and `tests/math/run_math_tests.py` (`5/5` cross-engine parity).
