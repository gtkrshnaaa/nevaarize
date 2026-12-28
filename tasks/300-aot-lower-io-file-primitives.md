---
id: 300
title: Lower generic io.FileExists, io.ReadFile, io.WriteFile, io.WriteFileAtomic, and system.exists/fileExists in True AOT
type: feat
status: done
goal: null
created_at: 2026-12-28T15:00:55+00:00
---

# Task 300: Lower Generic `io` File Primitives in True AOT

- [x] Add `stubs.fileExists` (`SYS_access(path, F_OK) == 0 ? 1 : 0`) in `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `io.FileExists`/`fileExists`, `io.ReadFile`/`readFile`, `io.WriteFile`/`writeFile`, `io.WriteFileAtomic`/`writeFileAtomic`, and `system.exists`/`fileExists` in `core/src/aot_compiler.cpp` reusing existing `stubs.fileRead` and `stubs.fileWrite`.
- [x] Build `bin/nevaarize` in ephemeral Docker (`clang++ -std=c++26 -Oz -flto`), verify `20,320`-byte zero-engine ELF64 `io` round-trip (`JIT == AOT`) and `tests/aot/runAotTests.nva` (`39/39`).
- [x] Probe `sovereign.nva` AOT build (advanced past all `io.*` calls to `type()` builtin).
- [x] Clean up ephemeral Docker image, commit, and push to `devv` and `main`.
