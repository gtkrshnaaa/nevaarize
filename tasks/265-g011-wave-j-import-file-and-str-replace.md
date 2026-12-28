---
id: 265
title: G011 Wave J - Compile-time IMPORT_FILE module inlining and freestanding string.replace
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:40:00+00:00
---

# Task 265: G011 Wave J (Multi-File True AOT + strReplace)

- [x] Add freestanding `strReplace(s, oldStr, newStr)` stub to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Add recursive compile-time `IMPORT_FILE` module inlining (`inlineImportedModules`) to `core/src/aot_compiler.cpp` with cycle guard and `alias$fn` mangling.
- [x] Wire `string.replace(s, oldStr, newStr)`.
- [x] Add Wave J tests (`import_file_multi_module`, `string_replace_freestanding`) to `tests/aot/runAotTests.nva` (`25/25` PASS).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 25/25`, `regressions 6/6`, full `examples/` audit: **`1,598/1,628` = `98.2%`**, `30` fail-closed, `0` ICEs), commit & push `devv` + `main`.
