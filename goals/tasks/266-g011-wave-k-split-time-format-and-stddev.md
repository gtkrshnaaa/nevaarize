---
id: 266
title: G011 Wave K - Freestanding string.split and time.format (UTC)
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:44:00+00:00
---

# Task 266: G011 Wave K (Split + UTC Time Format)

- [x] Add freestanding `strSplit(s, delim)` and `timeFormatUtc()` (`SYS_clock_gettime(CLOCK_REALTIME)` -> `YYYY-MM-DD HH:MM:SS`) stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `string.split(s, delim)` (with `exprElemKind` returning `ValKind::STRING`) and `time.format(fmt)` in `core/src/aot_compiler.cpp`.
- [x] Add Wave K test `string_split_freestanding` to `tests/aot/runAotTests.nva` (`26/26` PASS).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 26/26`, `regressions 6/6`, full `examples/` audit: **`1,602/1,628` = `98.4%`**, `26` fail-closed, `0` ICEs), commit & push `devv` + `main`.
