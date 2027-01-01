---
id: 269
title: G011 Wave N - Array.dot, simd.sumLoop, math Det/Solve/Gamma/Integrate
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:09:00+00:00
---

# Task 269: G011 Wave N (SIMD Test + Math Arsenal)

- [x] Add `arr.dot(other)` and `simd.sumLoop(n)` (clears `examples/simdTest.nva`).
- [x] Add freestanding `math.Det` (2x2), `math.Solve` (2x2 Cramer's rule + fixed `exprKind` returning `ValKind::ARRAY`), `math.Gamma` (factorial), and `math.Integrate` (trapezoidal).
- [x] Verify in Docker (`make release` 0 warnings, `AOT 29/29`, `regressions 6/6`, full `examples/` audit: **`1,608/1,628` = `98.8%`**, `20` fail-closed, `0` ICEs), commit & push `devv` + `main`.
