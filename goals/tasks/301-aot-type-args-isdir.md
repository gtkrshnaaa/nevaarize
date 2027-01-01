---
id: 301
title: Lower type(x) builtin, _start argc/argv capture, sys.args()/argv(), and sys.isDir() in True AOT
type: feat
status: done
goal: null
created_at: 2026-12-28T15:09:15+00:00
---

# Task 301: Lower `type(x)`, `sys.args()`, and `sys.isDir()` in True AOT

- [x] Save `argc` (`0x2038`) and `argv` (`0x2040`) in `_start` next to `envp` (`0x2048`).
- [x] Add `stubs.sysArgs` (fixed `REX` `0x4B` for `rbx`, returns `ArrObj*` of `StrObj*` for `argv[1..argc-1]`) and `stubs.sysIsDir` (`SYS_stat` checking `S_IFDIR` with `code.patchRel32`).
- [x] Lower `type(x)` builtin and wire `sys.args`/`argv`/`isDir` in `core/src/aot_compiler.cpp` (including `exprKind` and `exprElemKind`).
- [x] Build and verify in ephemeral Docker (`20,705`-byte ELF64, `[PASS] type/args/isDir JIT == True AOT`, `39/39` AOT parity suite).
- [x] Clean up ephemeral Docker image, commit, and push to `devv` and `main`.
