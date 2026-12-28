---
id: 256
title: G011 Wave A - Enforce 100% True AOT (no engine bundle) and add freestanding float SSE2 + printFloat
type: feature
status: active
goal: G011
created_at: 2026-12-28T01:29:00+00:00
---

# Task 256: G011 Wave A (100% True AOT + Float SSE2)

- [x] Re-open G011 honestly to `active`.
- [x] Add freestanding `printFloat(xmm0)` stub to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Add `float` SSE2 codegen (`addsd`/`subsd`/`mulsd`/`divsd`/`ucomisd`, `cvtsi2sd`/`cvttsd2si`, `xmm` ABI, `float(x)`/`int(x)` builtins) and `for i in Range(a, b)` to `core/src/aot_compiler.cpp`.
- [x] Remove silent Tier 2 bundle fallback from `nevaarize build` default so `nevaarize build` emits ONLY 100% True AOT ELF64 (zero Nevaarize engine inside) and fails closed with clear `error[aot.unsupported]` diagnostics for constructs not yet lowered.
- [x] Verify `tests/aot/runAotTests.nva` (pure ELF64 including `float`, `int_sum`, `fib`, `for Range`), verify `nevaarize` JIT remains 100% green (`regressions 6/6`, `typed 73/73`, `G006 18/18`), and re-measure True AOT count across `examples/` (`244/1628`, up from `150`, `0` ICEs).
