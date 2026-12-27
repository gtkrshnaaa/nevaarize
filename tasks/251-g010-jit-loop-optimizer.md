---
id: 251
title: G010 - Production-grade x86-64 JIT loop optimizer (LICM, 100M benchmark)
type: feature
status: done
goal: G010
created_at: 2026-12-27T23:42:17+00:00
closed_at: 2026-12-27T23:54:52+00:00
---

# Task 251: G010 Production-Grade JIT Loop Optimizer

- [x] Register G010 and audit `astOptimizer.cpp` and JIT loop emitters.
- [x] Implement safe condition-guarded Loop-Invariant Code Motion (LICM) in `core/src/astLicm.cpp`.
- [x] Add permanent regression test `tests/regressions/006-licm-purity-and-zero-iter-guard.nva` (`6/6` 3-way parity).
- [x] Verify `make release` (`0 warnings`), `typed 73/73`, `g006 18/18`, `math 5/5`, `performance 4/4`, `invariants 6/6`, and 100M cross-language benchmark (`struct_dot` typed `115.74 ms -> 99.81 ms`, `int_sum` typed `13.56 ms -> 11.90 ms`).
