---
id: "240"
title: "G007 Phase 1: Filesystem and path ergonomics in system stdlib"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G007 Phase 1: Filesystem and path ergonomics in system stdlib

## Description
Add Linux-native, zero-dependency path manipulation (`join`, `dirname`, `basename`, `ext`, `abs`, `normalize`) and filesystem operations (`exists`, `copy`, `move`, `tempDir`, `tempFile`, `readLines`, `writeAtomic`, `walk`, `glob`) to `SystemRuntime`, JIT bridge (`jit_system_bridge.cpp`, `jit_expr_part07.inc`), and reference evaluator (`evaluator_part02.inc`), reusing existing `fileExists`, `isDir`, `isFile`, `mkdirAll`, `removeAll`, `rename`, and `cwd`.

## Acceptance Criteria
- [x] Add path helpers in `SystemRuntime` (`pathJoin`, `pathDirname`, `pathBasename`, `pathExt`, `pathNormalize`, `pathAbs`)
- [x] Add filesystem helpers (`copyFile`, `moveFile`, `tempDir`, `tempFile`, `readLines`, `writeAtomic`, `walkDir`, `globPaths`)
- [x] Preserve `canRead()` / `canWrite()` sandbox checks and symlink safety (do not follow directory symlinks in `walk`)
- [x] Wire into `jit_internal.hpp`, `jit_system_bridge.cpp`, `jit_expr_part07.inc`, and `evaluator_part02.inc` with zero GC/longjmp hazards
- [x] Rebuild and verify with unit/integration tests + `invariants` inside Docker
