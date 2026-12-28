---
id: 268
title: G011 Wave M - Array vector methods, system path syscalls, and string.template
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:03:00+00:00
---

# Task 268: G011 Wave M (System + Template + Array Ops)

- [x] Add freestanding `pathJoin`, `pathDirname`, `pathBasename`, `pathExt`, and `strTemplate` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `array` methods (`.add`, `.sub`, `.mul`, `.scale`, `.sum` returning float matching JIT), `system` (`join`, `dirname`, `basename`, `ext`, `tempDir`, `exit`, `normalize`), and `string.template` in `core/src/aot_compiler.cpp`.
- [x] Verify in Docker (`make release` 0 warnings, `AOT 28/28`, `regressions 6/6`, full `examples/` audit: **`1,605/1,628` = `98.6%`**, `23` fail-closed, `0` ICEs), commit & push `devv` + `main`.
