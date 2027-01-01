---
id: "238"
title: "Emit direct XMM-to-XMM fast path for float compound assignments with pure-float calls"
type: "perf"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Perf] Emit direct XMM-to-XMM fast path for float compound assignments with pure-float calls

## Description
Eliminate redundant GP<->XMM domain-crossing bounces in `compileVarAssign` when compiling `acc = acc <op> rhs` for XMM-pinned `knownFloatVars` variables, where `rhs` is either a pure-float arithmetic/struct-field expression or a single-return pure inline float function call whose body is a pure-float arithmetic/struct-field expression.

## Acceptance Criteria
- [x] Add reusable pure-float XMM tree emitter helper in `core/include/jit.hpp` / `core/src/jit/jit_expr_part02.inc`
- [x] Use direct XMM-to-XMM emission in `core/src/jit/jit_stmt_part01.inc` for `lhs = lhs <op> rhs` when `lhs` is XMM-pinned float
- [x] Preserve exact IEEE-754 semantics and full dynamic fallback safety
- [x] Rebuild inside Docker sandbox and verify `struct_dot` drop on 10x scaled 9-target benchmark
- [x] Pass `typed`, `invariants`, `performance`, and `goals` suites
- [x] Commit on `devv`, push to `devv` and `main`, and clean up Docker artifacts
