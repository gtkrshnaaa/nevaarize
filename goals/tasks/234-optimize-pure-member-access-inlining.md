---
id: "234"
title: "Enable pure MEMBER_ACCESS inlining and zero-copy struct parameter aliasing in JIT"
type: "perf"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Perf] Enable pure MEMBER_ACCESS inlining and zero-copy struct parameter aliasing in JIT

## Description
Audit of `benchmarks/typed/latest_results.json` showed `struct_dot` trailing Zig/C/C++/Rust/Go/LuaJIT because `isPureInlineFunction` and `scanPureScalarExpr` rejected `NodeType::MEMBER_ACCESS`, blocking inlining of every pure struct helper (`dot`, `length`, `area`, `norm`, etc.). Enable `MEMBER_ACCESS` in both scanners and allow zero-copy aliasing of non-XMM identifier arguments in pure inline expansion.

## Acceptance Criteria
- [x] Allow `NodeType::MEMBER_ACCESS` in `isPureInlineFunction` and `scanPureScalarExpr`
- [x] Allow `bindAlias` for non-XMM `IDENTIFIER` arguments in pure inline expansion
- [x] Rebuild release binary inside Docker sandbox and verify zero regressions
- [x] Re-run 9-target cross-language benchmark (`benchmarks/typed/run_typed_cross_lang.py`) and record before/after speedups
- [x] Pass `typed`, `invariants`, `performance`, and `goals` suites

## Verification Evidence
- Cross-language `struct_dot`: `nevaarize-typed` `26.13ms` -> `11.61ms` (**2.25x faster**); `nevaarize-dynamic` `27.10ms` -> `23.76ms`.
- Cross-language `int_sum`: `nevaarize-typed` `3.84ms` vs `nevaarize-dynamic` `9.15ms` (**2.38x faster**, beating C++/C/Go/LuaJIT/Node).
- Cross-language `fib_rec`: `nevaarize-typed` `44.58ms` vs `nevaarize-dynamic` `51.78ms` (**1.16x faster**).
- `typed` overlay: `int_sum` `1.24ms` vs `3.55ms` (**2.86x**), `float_arith` `6.84ms` vs `7.60ms` (**1.11x**), `struct_dot` `3.21ms` vs `5.69ms` (**1.77x**).
- `typed` `73/73`, `G006` `18/18`, torture `6/6`, `invariants` green (`346` longjmp sites), `performance` `4/4` (startup `1152 KB`), `goals` `6` + `7/7`.
