---
id: 254
title: Harden nevaarize build with Rust-grade diagnostics, JSON output, and compile-time static checks
type: feature
status: done
created_at: 2026-12-28T00:28:00+00:00
closed_at: 2026-12-28T00:37:40+00:00
---

# Task 254: Mature `nevaarize build` Diagnostics and Static Checks

- [x] Added `core/include/aot_diag.hpp` and `core/src/aot_diag.cpp` rendering source snippets, line-number gutters, caret pointers, rule IDs, `help:` hints, and `--json-diagnostics` output.
- [x] Added compile-time static checks in `core/src/aot_compiler.cpp` (`aot.divzero`, `aot.arity`, `aot.unreachable`, actionable `aot.pure` hint).
- [x] Expanded `tests/aot/runAotTests.nva` (`7/7` PASS) verifying human snippet, JSON diagnostics, unreachable warning, Tier 1, and Tier 2.
- [x] Verified `make release` (`0 warnings`), `regressions 6/6`, `typed 73/73`, `G006 18/18`, and `invariants 6/6`.
