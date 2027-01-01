---
id: 267
title: G011 Wave L - Freestanding simd (cpuid + SSE2), math StdDev/Dot/Gcd/IsPrime/Popcnt, io.Write, float MOD
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:58:00+00:00
---

# Task 267: G011 Wave L (Math Arsenal + SIMD + io.Write)

- [x] Add freestanding `math.StdDev`, `math.Dot`, `math.Gcd`, `math.IsPrime`, `math.Popcnt` in `core/src/aot_compiler.cpp`.
- [x] Add freestanding `simd` module (`level` via `cpuid`, `detect`/`Detect`, `add`/`VectorAdd`, `sub`/`VectorSub`, `mul`/`VectorMul`, `Sum`, `Min`, `Max`, `VectorDot`).
- [x] Add `io.Write` alias and float `BinaryOp::MOD` fallback (clears `sobolQuasiMonteCarloDirectionVectors.nva`).
- [x] Verify in Docker (`make release` 0 warnings, `AOT 27/27`, `regressions 6/6`, full `examples/` audit: **`1,604/1,628` = `98.5%`**, `24` fail-closed, `0` ICEs), commit & push `devv` + `main`.
