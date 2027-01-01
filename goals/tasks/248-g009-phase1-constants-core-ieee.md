---
id: 248
title: G009 - High-performance mathematical arsenal for stdlib math
type: feature
status: done
goal: G009
created_at: 2026-12-27T13:37:30+00:00
closed_at: 2026-12-27T13:43:16+00:00
---

# Task 248: G009 Math Arsenal

- [x] Audit existing `core/include/simd.hpp`, `core/src/simd.cpp`, `core/stdlib/src/math.cpp`, and JIT math wiring.
- [x] Implement Phases 1-3 in `core/stdlib/include/math_arsenal.hpp` and `core/stdlib/src/math_arsenal.cpp`.
- [x] Implement Phases 4-5 in `core/stdlib/src/math_linalg.cpp` with runtime SSE2/AVX2/AVX-512 dispatch reusing `hasSIMD()`.
- [x] Wire all constants and functions via `core/src/jit/jit_math_bridge.cpp`, `math.cpp`, `evaluator_part03.inc`, `jit_internal.hpp`, `jit_expr_part07.inc`, `jit_expr_part12.inc`, and `grammar_registry.cpp`.
- [x] Add docs (`core/src/docs_modules.cpp`, `docs/stdlib/math.md`), 3 typed examples (`examples/typed/math/`), and `tests/math/run_math_tests.py` (`5/5` parity).
- [x] Verify all runtime and static invariant suites green inside Docker.
