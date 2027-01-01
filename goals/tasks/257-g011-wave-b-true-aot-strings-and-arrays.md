---
id: 257
title: G011 Wave B - Freestanding mmap allocator, strings, and arrays in True AOT
type: feature
status: done
goal: G011
created_at: 2026-12-28T01:49:00+00:00
---

# Task 257: G011 Wave B (True AOT Heap + Strings + Arrays)

- [x] Add freestanding Linux `SYS_mmap` bump allocator (`allocBytes`) and runtime helpers (`printStr`, `strConcat`, `strEq`, `arrAlloc`, `arrPush`, `arrLen`, `printArrInt`) to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Extend `PureEligibility` and `TrueAotEmitter` in `core/src/aot_compiler.cpp` with `ValKind::STRING` and `ValKind::ARRAY`:
  - `LITERAL_STRING` expressions, variables, parameters, and return types (passing strings to user functions!)
  - `string + string` concatenation, `string == / != string`, `len(s)`
  - `ARRAY_LITERAL`, `INDEX_ACCESS`, `INDEX_ASSIGN`, `len(a)`, `push`/`Push`, `for (x in arr)`
  - `array<T>` / `string` type annotations
- [x] Add Wave B tests to `tests/aot/runAotTests.nva` verifying zero-engine True AOT parity against JIT (`11/11` PASS).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 11/11`, `regressions 6/6`), re-audit `examples/` (`543/1628`, +299, `0` ICEs), commit atomically on `devv`, and push `devv` + `main`.
