---
id: 270
title: G011 Wave O - Freestanding string.format and system fs syscalls (open/read/write/unlink)
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:23:00+00:00
---

# Task 270: G011 Wave O (Format + File Syscalls)

- [x] Add freestanding `strFormat`, `toCStr`, `fileWrite`, `fileRead`, `fileUnlink` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `string.format`, `system.tempFile`, `system.writeAtomic`, `system.readLines`, `system.remove` in `core/src/aot_compiler.cpp`.
- [x] Add Wave O test `system_fs_syscalls_and_str_format` to `tests/aot/runAotTests.nva` (`30/30` PASS).
- [x] Verify in Docker (`make release` 0 warnings, `AOT 30/30`, `regressions 6/6`, full `examples/` audit: **`1,610/1,628` = `98.9%`**, `18` fail-closed, `0` ICEs), commit & push `devv` + `main`.
