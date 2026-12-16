---
id: "159"
title: "Harden Nevaarize runtime contract, GC rooting, JIT invariants, and verification gate"
type: "hardening"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Harden Nevaarize runtime contract, GC rooting, JIT invariants, and verification gate

## Description
Harden Nevaarize runtime contract, GC rooting, JIT invariants, and verification gate

## Acceptance Criteria
- [x] Runtime contract frozen in `docs/internals/runtime-contract.md` with scalar, container, exception, async, GC, and resource-policy semantics
- [x] `--verify-jit` cross-checks optimized JIT, no-opt JIT, and C++ reference evaluator with captured exit/stdout parity
- [x] GC uses explicit `RootHandle`/`RootSet` roots and typed tracing for arrays, maps, structs, and forwarded map/array aliases
- [x] Runtime allocation and string bridge helpers root live pointers across collection
- [x] JIT codegen validates code-buffer patch bounds, prologue/epilogue invariants, frame alignment, unresolved patch absence, and executable-mapping failures
- [x] Mechanically checked GC and codegen invariant harnesses pass (`23/23` GC checks, `13/13` codegen checks)
- [x] Adversarial boundary matrix covers loop/block boundaries, packed arrays, aliases, mixed arrays, map growth, structs, exceptions, integer wrap, shifts, NaN, and traps across JIT/no-opt/evaluator/stress-GC
- [x] Full 1265-example corpus passes under stress-GC with `NEVAARIZE_GC_VERIFY=1`, under ASan/LSan, and under UBSan
- [x] TSan async suites pass inside the sandbox with unconfined personality
- [x] Strict verification gate runs dependency policy, all regression/sanitizer suites, adequacy `100/100`, 10000/10000 differential tests, fuzzing, Valgrind memory check, invariants, adversarial matrix, stress/asan/ubsan examples, TSan, and full example verification
- [x] Documentation and runtime contract cross-references updated in README and internals docs

## Verification Evidence
- `./scripts/test.sh verify` exited 0 on Ubuntu 26.04.1 LTS Docker sandbox.
- Adequacy: `100/100`; golden/negative/torture: `23/23` on release, stress-GC, ASan/LSan, and UBSan binaries.
- Differential: `10000/10000` checked without mismatch across no-opt/evaluator/IR-opt modes.
- Contract parity: optimized JIT, no-opt JIT, and evaluator agreed on golden deterministic suite and adversarial matrices.
- Examples: `1265/1265` under stress-GC with GC invariants, `1265/1265` under ASan/LSan, `1265/1265` under UBSan, `1265/1265` under release runner.
- TSan: `tests/golden/07_async_concurrency.nva` and `tests/torture/recursion_and_async_torture.nva` passed.
- Valgrind: `tests/torture/memory_gc_torture.nva` passed with `ERROR SUMMARY: 0 errors from 0 contexts`; full example corpus passed cleanly (1264/1265 in parallel batch with only `concurrentStress.nva` exceeding the 180s batch timeout, then `concurrentStress.nva` passed separately in 4m11s with exit 0 and no Valgrind errors).
- Concrete latent bug exposed and fixed: GC map tracing skipped forwarded maps (`size < 0`), which caused use-after-free under stress-GC in CRDT and rich example workloads; covered by `testForwardedMapTracing` and the container alias adversarial matrix.

## Context / Notes
- Conservative stack scanning remains as a compatibility safety net for unconverted JIT temporaries and native helper frames; new runtime helpers must use explicit roots or scoped GC locks per the runtime contract.
- Floating-point reassociation latitude for recognized pure additive accumulators is explicitly defined in the runtime contract.
