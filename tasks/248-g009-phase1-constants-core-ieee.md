---
id: 248
title: G009 Phase 1 - Math constants, core numerics, IEEE-754 predicates, and JIT lowering
type: feature
status: active
goal: G009
created_at: 2026-12-27T13:37:30+00:00
---

# Task 248: G009 Phase 1

- [x] Audit existing `core/include/simd.hpp`, `core/src/simd.cpp`, `core/stdlib/src/math.cpp`, and JIT math wiring.
- [ ] Add `core/stdlib/include/math_arsenal.hpp` and `core/stdlib/src/math_arsenal.cpp` with Phase 1 constants, core numerics, and IEEE-754 predicates.
- [ ] Add `core/src/jit/jit_math_bridge.cpp` and wire Phase 1 constants/functions into `math.cpp`, `evaluator_part03.inc`, `jit_internal.hpp`, `jit_expr_part07.inc`, `jit_expr_part12.inc`, and `grammar_registry.cpp`.
- [ ] Add direct x86-64 SSE2 lowering for hot scalar `Abs`, `Sqrt`, `Min`, `Max`, `Trunc` where applicable (preserving IEEE-754 semantics and NaN/signed-zero parity).
- [ ] Verify Phase 1 inside Docker (`jit == --jit-no-opt == --eval-oracle`).
