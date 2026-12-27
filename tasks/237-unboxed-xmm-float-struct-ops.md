---
id: "237"
title: "Emit unboxed XMM scalar fast path for proven-float struct field ops"
type: "perf"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Perf] Emit unboxed XMM scalar fast path for proven-float struct field ops

## Description
Eliminate GP<->XMM boxing/unboxing bounces and runtime type-tag checks when compiling `BINARY_OP` (`+`, `-`, `*`, `/`) over expressions involving proven non-nullable float struct fields (e.g., `a.x * b.x + a.y * b.y`) and propagate the XMM fast path directly into loop accumulators (`acc = acc + expr`).

## Acceptance Criteria
- [x] Emit direct `movsd` / `mulsd` / `addsd` / `subsd` / `divsd` XMM fast path for proven-float `BINARY_OP` and `MEMBER_ACCESS`
- [x] Preserve exact IEEE-754 floating-point semantics and full safety for nullable/untyped structs
- [x] Rebuild inside Docker sandbox with zero errors
- [x] Re-run 10x scaled 9-target cross-language benchmark with exact checksum parity
- [x] Pass `typed`, `invariants`, `performance`, and `goals` suites
- [x] Commit on `devv` and push to both `devv` and `main`
