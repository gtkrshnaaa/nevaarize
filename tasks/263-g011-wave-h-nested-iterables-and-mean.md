---
id: 263
title: G011 Wave H - True AOT for-in nested/map arrays, TASK/FUNC annotations, math.Mean, and simd.level
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:25:00+00:00
---

# Task 263: G011 Wave H (Nested Iterables + Task/Func Types + math.Mean)

- [x] Add `TypeKind::TASK` and `TypeKind::FUNC` to `PureEligibility::isSupportedType`.
- [x] Fix `for-in` iterable type inference for `array<array<T>>`, `map<K, array<V>>[k]`, and untyped array parameters, plus `forDepth_` nested slot isolation.
- [x] Add freestanding `math.Mean(arr)` and `math.Sum(arr)` lowering.
- [x] Verify all suites green (`make release` 0 warnings, `AOT 22/22`, `regressions 6/6`, full `examples/` audit: **`1,592/1,628` = `97.8%`**, `36` fail-closed, `0` ICEs), commit & push `devv` + `main`.
