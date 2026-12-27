---
id: "236"
title: "Optimize TRE recursive fast path and struct field access"
type: "perf"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Perf] Optimize TRE recursive fast path and struct field access

## Description
Narrow the remaining gap against C, C++, Rust, and Zig on the 10x scaled cross-language workloads using general, production-grade JIT optimizations with zero dynamic-mode regressions:
1. Binary self-recursive int TRE fast path (`core/src/jit/jit_compiler_part06.inc`): move the stack-depth check out of the non-recursing tail-loop and inline 1-level base-case calls when `n - k1 <= baseBound`.
2. Struct member access (`core/src/jit/jit_expr_part12.inc` and variable tracking): eliminate redundant runtime type-tag checks (`cmp [rbp + typeOffset], 7`) and enable direct unboxed field loading when the receiver is a proven non-null struct local.

## Acceptance Criteria
- [x] Move `remainingDepth` check to `fastEntry` and add 1-level base-case inline check in `jit_compiler_part06.inc`
- [x] Track proven struct locals safely and eliminate redundant struct type-tag guards in `jit_expr_part12.inc`
- [x] Rebuild inside Docker sandbox with zero errors
- [x] Re-run 10x scaled 9-target cross-language benchmark with exact checksum parity
- [x] Pass `typed`, `invariants`, `performance`, and `goals` suites
