---
id: 259
title: G011 Wave D - Freestanding time/math/string/io stdlib lowering and BSS globals in True AOT
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:03:00+00:00
---

# Task 259: G011 Wave D (Zero-Engine Stdlib + BSS Globals)

- [x] Add freestanding Linux syscall & pure x86-64 stubs (`timeNowNs`, `timeSleepMs`, `strSubstr`, `strCharCodeAt`, `strIndexOf`, `strToCase`, `strEndsWith`, `strStartsWith`, `strTrim`) to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Extend `core/src/aot_compiler.cpp` with:
  - Module-level global variables stored in RW BSS (`0x600010 + idx * 8`).
  - Alias tracking for `IMPORT_STDLIB` (`time`, `math`, `string`, `io`).
  - Pure zero-engine lowering for `time`, `io`, `math`, and `string` with exact JIT parity (`substring(s, start, len)`, `math.Abs` float).
- [x] Add Wave D tests to `tests/aot/runAotTests.nva` verifying zero-engine True AOT == JIT parity (`17/17` PASS).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 17/17`, `regressions 6/6`), re-audit `examples/` (`1,139/1,628` = `70.0%`, +304, `0` ICEs), commit & push `devv` + `main`.
