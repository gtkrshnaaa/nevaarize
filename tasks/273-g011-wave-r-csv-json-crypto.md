---
id: 273
title: G011 Wave R - Freestanding csv, json, and crypto.SHA256Hex
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:40:00+00:00
---

# Task 273: G011 Wave R (Freestanding CSV, JSON, SHA-256)

- [x] Add freestanding `csvParseString`, `jsonParseString`, `jsonStringify`, and `cryptoSha256Hex` (FIPS 180-4 SHA-256) stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Allow and wire `csv`, `json`, and `crypto` stdlib modules in `core/src/aot_compiler.cpp` (`IMPORT_STDLIB`, `exprKind`, `exprElemKind`, `emitStdlibCall`).
- [x] Add Wave R test to `tests/aot/runAotTests.nva` (`33/33` PASS), verify `make release` 0 warnings, `AOT 33/33`, `regressions 6/6`, re-audit `examples/`, commit & push `devv` + `main`.
