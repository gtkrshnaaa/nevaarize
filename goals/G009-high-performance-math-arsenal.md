---
id: G009
title: High-performance mathematical arsenal for stdlib math
status: planned
priority: high
created_at: 2026-12-27T13:30:34+00:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: null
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

- [ ] Constants: `Pi`, `Tau`, `E`, `Ln2`, `Ln10`, `Sqrt2`, `Inf`, `NaN`, `Eps` (preserving existing `PI` and `E`).
- [ ] Core functions: `Log2`, `Exp2`, `Expm1`, `Log1p`, `Cbrt`, `Hypot`, `Fma`, `Trunc`, `Sign`, `Clamp`, `Lerp`, `CopySign`, `IsNaN`, `IsInf`, `IsFinite`.
- [ ] Lower hot scalar ops (`Abs`, `Sqrt`, `Min`, `Max`, `Fma`, `Trunc`) directly to x86-64 SSE2/AVX/FMA instructions in the JIT fast path where proven float/int.

### Phase 2: Hyperbolic and Special Functions

- [ ] Hyperbolic functions: `Sinh`, `Cosh`, `Tanh`, `Asinh`, `Acosh`, `Atanh`.
- [ ] Special functions: `Erf`, `Erfc`, `Gamma`, `Lgamma`, `Beta`.

### Phase 3: Number Theory, Combinatorics, and Bit Ops

- [ ] Number theory and combinatorics: `Gcd`, `Lcm`, `ModPow`, `ModInv`, `IsPrime`, `NextPrime`, `Factorial`, `Perm`, `Comb`.
- [ ] Hardware-accelerated bit ops (`Popcnt`, `Clz`, `Ctz`) leveraging x86-64 instructions (`popcnt`, `lzcnt`/`bsr`, `tzcnt`/`bsf`).

### Phase 4: Statistics and SIMD Vector/Matrix Kernels

- [ ] Statistics over typed arrays: `Sum`, `Mean`, `Variance`, `StdDev`, `Median`, `Quantile`, `Covariance`, `Correlation`.
- [ ] Linear algebra kernels with AVX2/AVX-512/SSE4.2 dispatch reusing `core/include/simd.hpp`: `Dot`, `Norm`, `Normalize`, `Cross`, `MatMul`, `MatTranspose`, `Det`, `Solve`.

### Phase 5: Numerical Methods and FFT

- [ ] Numerical methods: `Integrate` (Simpson / adaptive quadrature), `Diff` (central finite difference), `Root` (Brent / Newton).
- [ ] Spectral transforms: radix-2 `Fft` / `Ifft`.

### Phase 6: Tests, Examples, Docs, and Performance Gate

- [ ] Wire all new functions into evaluator, JIT stdlib bridge, validator (`grammar_registry.cpp`), LSP, and G005/G006 type signatures.
- [ ] Add accuracy, edge-case (NaN/Inf/signed zero/overflow), and SIMD parity tests across JIT, `--jit-no-opt`, and `--eval-oracle`.
- [ ] Add concise functional-first typed examples under `examples/` using `import stdlib math as m`, `function main(): void`, and `main()`.
- [ ] Update `docs/stdlib/math.md`, HTML docs, and embedded `nevaarize docs module math`.
- [ ] Run benchmarks and confirm zero regression on startup RSS and existing suites, with strict speed gains on JIT-lowered and SIMD-dispatched math kernels.

## Completion Criteria

- [ ] All Phase 1 constants, core numerics, IEEE-754 predicates, and JIT scalar lowerings pass accuracy and edge-case tests while preserving existing `math` API compatibility.
- [ ] All Phase 2 hyperbolic and special functions pass accuracy and boundary tests.
- [ ] All Phase 3 number theory, combinatorics, and hardware bit ops pass functional and overflow tests.
- [ ] All Phase 4 statistics and SIMD-dispatched linear algebra kernels pass parity and accuracy tests.
- [ ] All Phase 5 numerical methods and FFT/IFFT routines pass convergence and round-trip accuracy tests.
- [ ] All new symbols are wired across evaluator, JIT bridge, grammar registry, LSP, docs (`docs/stdlib/math.md`, HTML docs, `nevaarize docs module math`), and functional-first typed examples.
- [ ] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes with zero startup/RSS regression and verified speed gains on lowered/SIMD kernels.

## Verification Evidence Contract

When G009 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: test counts, IEEE-754 edge-case and SIMD parity outcomes, startup/peak RSS metrics, and JIT/SIMD math benchmark gains
- Task: final G009 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Timeline

- 2026-12-27T13:30:34+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-6 covering constants/core numerics/IEEE-754 predicates/JIT lowering, hyperbolic and special functions, number theory/combinatorics/bit ops, statistics and SIMD linear algebra, numerical methods and FFT, and tests/examples/docs/performance gate.
