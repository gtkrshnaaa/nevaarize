---
id: 260
title: G011 Wave E - True AOT .size, .pop, .has, .keys, .remove + math pow/IsNaN/Cbrt
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:09:00+00:00
---

# Task 260: G011 Wave E (Collection Methods + Final Math Helpers)

- [x] Add `mapHas`, `mapKeys`, and `arrRemove` freestanding stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Extend `core/src/aot_compiler.cpp` with `.size()`, `.pop()`, `.has(k)`, `.keys()`, `.remove(i)`, plus `math.pow`/`Pow`, `math.IsNaN`, `math.Cbrt`, `math.Random`/`RandomInt` (`SYS_getrandom`).
- [x] Add Wave E tests to `tests/aot/runAotTests.nva` verifying zero-engine True AOT == JIT parity (`18/18` PASS, `arr.remove` returns `true` matching JIT).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 18/18`, `regressions 6/6`), re-audit `examples/` (`1,572/1,628` = `96.6%`, +433, `0` ICEs), commit & push `devv` + `main`.
