---
id: "235"
title: "Add register-only System V ABI fast path for binary self-recursive int functions"
type: "perf"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Perf] Add register-only System V ABI fast path for binary self-recursive int functions

## Description
Compile pure 1-parameter binary linear self-recursive integer functions (such as `fib`, `lucas`, etc.) into a direct register-only System V x86-64 ABI inner loop (`RDI=n`, `RSI=remainingDepth`, `RAX=result`) with zero per-call TLS traffic, zero dual-word boxing, and zero frame zeroing while keeping full stack-depth overflow protection and dynamic fallback if called with a non-int argument.

## Acceptance Criteria
- [x] Emit register-only recursive fast path in `core/src/jit/jit_compiler_part05.inc` with `arg0.type == INT` guard and fallback
- [x] Preserve exact remaining-depth overflow check via `RSI` calling `jit_call_depth_overflow`
- [x] Rebuild inside Docker sandbox and verify zero regressions
- [x] Re-run 9-target cross-language benchmark and record `fib_rec` speedup vs C, C++, Rust, and Zig
- [x] Pass `typed`, `invariants`, `performance`, and `goals` suites
