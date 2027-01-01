---
id: "196"
title: "Optimize generic counted string append loops and harden remaining OOM bridge paths"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Optimize generic counted string append loops and harden remaining OOM bridge paths

## Description
Optimize generic counted string append loops and harden remaining OOM bridge paths

## Acceptance Criteria
- [x] Generic counted string append loops with non-aliasing RHS reserve once, append in place, and grow geometrically
- [x] Prepend and self-referential RHS loops stay on scalar path and preserve semantics
- [x] Remaining jit_value_to_result call sites and CSV row conversion use non-throwing try conversions before raising
- [x] Verified benchmark includes String Append category with checksum, throughput floor, and RSS ceiling
- [x] Torture parity and performance suites remain green

## Verification Evidence
- `jit_string_append_any` reuses shared `JitTextPart` formatting, appends in place when capacity allows, and grows geometrically otherwise; JIT generic loop pre-loop clones with `jit_string_reserve_append` to preserve aliases.
- `generic_string_append_torture.nva` verifies variable/literal append, alias preservation, non-string fallback, self-reference fallback, and prepend ordering; verify-jit parity passes.
- `bench_verified.nva` adds String Append: ~88M ops/sec versus ~134k ops/sec generic concat, checksum=100000; performance suite 4/4 with 9 categories/checksums.
- All jit_value_to_result callers now destroy C++ locals before raising OOM; CSV row conversion uses try allocations and null/empty paths preserve prior empty-array behavior.
- Golden/negative/torture passed 28/28 under GC verify.

## Context / Notes
- Target files: core/src/jit/jit_runtime.cpp, core/src/jit/jit_stmt.cpp, core/src/jit/jit_stdlib_bridge.cpp, core/include/jit_internal.hpp, languagebench/bench_verified.nva, tests/performance/run_benchmark_tests.py, tests/torture/generic_string_append_torture.nva
- Dependencies: None
