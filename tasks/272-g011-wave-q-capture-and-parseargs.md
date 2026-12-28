---
id: 272
title: G011 Wave Q - Freestanding system.capture (pipe2/fork/execve/wait4), system.parseArgs, and heterogeneous array ops
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:35:00+00:00
---

# Task 272: G011 Wave Q (Subprocess Capture + CLI ParseArgs + Delimited Continuations)

- [x] Add freestanding `sysCapture(cmd, argsArr)` (`SYS_pipe2`, `SYS_fork`, `SYS_dup2`, `SYS_execve`, `SYS_read`, `SYS_wait4`) and `sysParseArgs(arr)` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `system.capture` and `system.parseArgs` + allow heterogeneous array integer ops in `core/src/aot_compiler.cpp`.
- [x] Add Wave Q test `system_capture_and_parse_args` to `tests/aot/runAotTests.nva` (`32/32`), build & verify in Docker (`make release` 0 warnings, `AOT 32/32`, `regressions 6/6`), re-audit `examples/`, commit & push `devv` + `main`.
