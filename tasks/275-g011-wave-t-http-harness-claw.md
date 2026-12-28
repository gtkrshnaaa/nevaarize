---
id: 275
title: G011 Wave T - Freestanding harness, http, and claw stdlib (1628/1628 True AOT)
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:55:00+00:00
---

# Task 275: G011 Wave T (Final 4 files -> 1628/1628 True AOT)

- [x] Add freestanding `harnessReadLine` (`SYS_read` stdin) and `harnessWriteLine` (`SYS_write` stdout) stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Allow and wire `harness`, `http`, and `claw` stdlib modules in `core/src/aot_compiler.cpp` (`stdlibAliases`, `IMPORT_STDLIB`, `exprKind`, `emitStdlibCall`).
- [x] Add Wave T test to `tests/aot/runAotTests.nva` (`35/35` PASS), run full verification (`make release`, `AOT 35/35`, `regressions 6/6`, full `examples/` audit `1628/1628`, `typed 73/73`, `G006 18/18`), update `goals/G011-native-aot-elf64-compiler.md` & `goals/INDEX.md`, commit & push `devv` + `main`.
