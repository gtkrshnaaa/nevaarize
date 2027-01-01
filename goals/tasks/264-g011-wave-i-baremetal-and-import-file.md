---
id: 264
title: G011 Wave I - Freestanding baremetal syscalls, IMPORT_FILE inlining, and string.replace/template
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:34:00+00:00
---

# Task 264: G011 Wave I (Real Baremetal Syscalls + Module Inlining)

- [x] Add freestanding `baremetal` Linux x86-64 syscalls (`mmap`, `munmap`, `activeRegions`, `pageSize`, `cpuCount`, `numaNodes`, `monotonicNs`, `writeI64`/`readI64`, `writeF64`/`readF64`, `writeI32`/`readI32`, `writeU64`/`readU64`, `writeF32`/`readF32`, `writeByte`/`readByte`, `eventfd`, `eventfdWrite`, `eventfdRead`, `epollCreate`, `epollCtl`, `epollWait`, `closeFd`) to `core/src/aot_compiler.cpp` (with `bmActiveRegions` at RW BSS `0x602000`).
- [x] Add Wave I test `baremetal_syscalls_and_epoll` to `tests/aot/runAotTests.nva` (`23/23` PASS), verify in Docker (`make release` 0 warnings, `regressions 6/6`, full `examples/` audit: **`1,596/1,628` = `98.0%`**, `32` fail-closed, `0` ICEs), commit & push `devv` + `main`. (`IMPORT_FILE` moves to Wave J `task-265`.)
