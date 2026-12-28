---
id: 258
title: G011 Wave C1 - True AOT .length, >6 params, nil/nullable, structs, maps, and tuples
type: feature
status: done
goal: G011
created_at: 2026-12-28T01:57:00+00:00
---

# Task 258: G011 Wave C1 (Aggregates + ABI + Nullable + Tuples)

- [x] Add freestanding `map` stubs (`mapAlloc`, `mapSet`, `mapGet`) helpers to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Extend `core/src/aot_compiler.cpp` with:
  - `.length` property on `array` and `string`
  - `> 6` function parameters (System V stack args + fixed `REX.B` encoding for `r8`/`r9`)
  - `LITERAL_NIL` and nullable `T?`
  - `STRUCT_DECL`, `STRUCT_INIT`, field `MEMBER_ACCESS`, `MEMBER_ASSIGN`
  - `MAP_LITERAL` and map `INDEX_ACCESS` / `INDEX_ASSIGN`
  - `lowerG006Ast(ast)` integration for `TUPLE_ASSIGN`, `ENUM_DECL`, and `result<T, E>`
- [x] Add Wave C tests to `tests/aot/runAotTests.nva` verifying zero-engine True AOT == JIT parity (`15/15` PASS).
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 15/15`, `regressions 6/6`), re-audit `examples/` (`835/1628`, +292, `0` ICEs), commit & push `devv` + `main`.
