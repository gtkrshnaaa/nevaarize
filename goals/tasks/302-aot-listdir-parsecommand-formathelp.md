---
id: 302
title: Lower system.listDir, system.parseCommand, and system.formatHelp in True AOT
type: feat
status: done
goal: null
created_at: 2026-12-28T15:19:04+00:00
---

# Task 302: Lower `system.listDir`, `parseCommand`, and `formatHelp` in True AOT

- [x] Add `stubs.sysListDir`, `stubs.sysParseCommand`, and `stubs.sysFormatHelp` in `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `listDir`, `parseCommand`, and `formatHelp` in `core/src/aot_compiler.cpp` (`exprKind`, `exprElemKind`, `mod == "system"`).
- [x] Build `bin/nevaarize` in ephemeral Docker (`clang++ -std=c++26 -Oz -flto`), verify `JIT == True AOT` on `listDir`/`parseCommand`/`formatHelp` + `39/39` AOT suite.
- [x] Build standalone zero-engine ELF64 **`nevaarize build products/framework/supremacy/engine/cli/sovereign.nva -o /tmp/supremacy`** and verify `./supremacy sovereign version`, `./supremacy sovereign help`, and `./supremacy sovereign routes`.
- [x] Clean up ephemeral Docker image, commit, and push to `devv` and `main`.

## Verification Evidence

- Scripting suite: `6/6`, including `cli_parse_args`, `cli_parse_command_and_help`, and `process_capture_and_timeout`.
- AOT parity suite: `39/39`.
- Full parity probe: `diff -u` JIT vs True AOT matched byte-for-byte across all `parseCommand` cases, `formatHelp` variants, and `listDir` edge cases.
- Standalone sovereign ELF64 built (`48038` bytes, zero Nevaarize engine); `version`, `help`, and `routes` outputs matched JIT byte-for-byte.
- Ephemeral `nevaarize-aot-t302:local` image removed after verification.
