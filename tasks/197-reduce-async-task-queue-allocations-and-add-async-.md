---
id: "197"
title: "Reduce async task queue allocations and add async throughput gate"
type: "performance"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Performance] Reduce async task queue allocations and add async throughput gate

## Description
Reduce async task queue allocations and add async throughput gate

## Acceptance Criteria
- [x] ThreadPool queue uses move-only task callable without std::function copies
- [x] JITTask stores function pointer, argument count, inline small argument buffer, and overflow vector
- [x] Async spawn lambdas capture only the task handle
- [x] Verified benchmark includes Async Tasks checksum, throughput floor, and RSS gate
- [x] Async parity and performance gates pass

## Verification Evidence
- `ThreadPoolTask` uses `std::move_only_function`; `JITTask` holds `runFn`, `argCount`, inline 2-argument buffer, and overflow args, removing per-task vector and lambda captures.
- Async benchmark improved from ~541k to ~565k tasks/sec; verified suite now has 10 categories and 10 checksums, passing with checksum=50005000.
- Performance suite 4/4 passed; async fixtures and generic append parity pass.

## Context / Notes
- Target files: core/include/threadPool.hpp, core/src/jit/jit_runtime.cpp, languagebench/bench_verified.nva, tests/performance/run_benchmark_tests.py, docs/internals/testing-and-hardening-plan.md
- Dependencies: None
