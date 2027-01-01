---
id: 261
title: G011 Wave F - True AOT map.values, intToStr/str(), math NaN/Inf/Eps/Hypot/Mean, time.clock
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:15:00+00:00
---

# Task 261: G011 Wave F (Final Quick-Win Polish + Goal Closure Assessment)

- [x] Add `mapValues` and `intToStr` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Extend `core/src/aot_compiler.cpp` with `.values()`, `str(x)` builtin, `math.NaN`/`Inf`/`Eps`/`Hypot`, `time.clock()`, and `for (k in map)`.
- [x] Run full verification suite in Docker (`make release` 0 warnings, `AOT 19/19`, `regressions 6/6`, `typed 73/73`, `G006 18/18`, full `examples/` audit: `1,575/1,628` = `96.7%`, `53` fail-closed, `0` ICEs).
- [x] Update `goals/G011-native-aot-elf64-compiler.md` with honest verified progress (pure zero-engine True AOT count + remaining 53 fail-closed list), commit & push `devv` + `main`, and clean up temporary Docker image/cache.
