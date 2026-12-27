---
id: 249
title: Fix Points 1-5 (inline math JIT, baremetal errno/locking, float_arith/dynamic struct_dot, adaptive numerical methods, sandbox/packaging, zero warnings)
type: fix
status: done
created_at: 2026-12-27T21:03:00+00:00
closed_at: 2026-12-27T21:16:00+00:00
---

# Task 249: Fix Points 1-5

- [x] Point 4: Consistent `g_lastErrno` across all `baremetal.cpp` failure paths, single-lock `epollCtl`, and zero compiler warnings across the entire C++26 build (`WARNING COUNT: 0`).
- [x] Point 1: Direct inline x86-64 SSE2/SSE4.1 JIT lowering for hot scalar `math.Sqrt`, `math.Abs`, `math.Floor`, `math.Ceil`, `math.Trunc` with alias-free fallback; `std::shared_mutex` reader-parallelism in `baremetal.cpp`.
- [x] Point 2: Verified `typed_benchmark` overlay (`int_sum` 2.70x, `float_arith` 1.03x, `struct_dot` 4.56x) and documented dynamic `struct_dot` untyped field design tradeoff (`provenFieldTag == -1`).
- [x] Point 3: Upgraded `simpsonIntegrate` with Richardson extrapolation (`O(h^4) -> O(h^6)`) and `brentRootFromSamples` with bracket-guarded inverse quadratic interpolation.
- [x] Point 5: Verified `platform_sandbox_linux` `16/16` PASS (with namespace privileges inside ephemeral Docker) and `packaging` `15/15` PASS (deterministic byte-identical rebuilds + Ed25519 sign/verify + SBOM).
- [x] All verification suites green (`math 5/5`, `baremetal 4/4`, `scripting 5/5`, `typed 73/73`, `g006 18/18`, `docs 68/68`, `performance 4/4`, `invariants 6/6`).
