---
id: G008
title: Native Linux x86-64 baremetal standard library
status: planned
priority: high
created_at: 2026-12-27T12:02:10+00:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: null
---

# [Goal G008] Native Linux x86-64 Baremetal Standard Library

## Objective

Provide a clean, zero-dependency, Linux x86-64-native `baremetal` standard library (`import stdlib baremetal as bm`) that gives Nevaarize direct, ergonomic control over virtual memory, CPU scheduling, zero-copy I/O, kernel event primitives, and typed raw memory access while keeping normal `.nva` code safe and preserving startup time, peak RSS, and all Nevaarize Absolute Development Principles (Linux x86-64 only, zero external C++ dependencies, current C++26 standard, frozen grammar, no underscores in Nevaarize identifiers, highest speed and lowest resource use, and strict verification).

## Safety and Capability Design

- Gate privileged or destructive operations properly under Nevaarize's existing capability/sandbox model (`runtime_policy.hpp`) so sandboxed workers cannot bypass isolation.
- Validate all bounds, alignments, sizes, and file descriptors deterministically, returning explicit error codes/values instead of crashing or causing UB.
- Ensure proper handle cleanup (RAII on process shutdown and explicit close/unmap) to prevent fd and mapping leaks.
- Keep normal `.nva` code free of overhead and preserve 100% backwards compatibility.

## Prerequisites

- G007 (`goals/G007-native-linux-scripting-and-automation-stdlib.md`) achieved and pushed.

## Scope and Ordered Implementation Phases

### Phase 1: Virtual Memory and Typed Raw Region Access

- [ ] Inspect existing `buffer` and `system` modules first to avoid duplication.
- [ ] Add safe handle-based `mmap`, `munmap`, `mprotect`, `madvise`, and `memfdCreate` primitives.
- [ ] Add bounds-checked, alignment-aware typed read/write helpers (`i32`, `u32`, `u64`, `f32`, `byte`) at byte offsets on mapped regions for zero-GC hot paths and arena-style allocation.

### Phase 2: CPU, Scheduler, and Kernel Introspection

- [ ] Add CPU affinity (`setAffinity`, `getAffinity`), core/NUMA topology queries, page size, clock/monotonic high-res helpers, and `rlimit` query/set (respecting sandbox bounds).

### Phase 3: Kernel Event and Zero-Copy I/O Primitives

- [ ] Add Linux-native `eventfd`, `timerfd`, `signalfd`, and minimal `epoll` helpers (`epollCreate`, `epollCtl`, `epollWait`).
- [ ] Add zero-copy data transfer helpers (`sendfile` / `splice`) with clean error handling.

### Phase 4: Tests, Security Probes, Examples, Docs, and Benchmark Gate

- [ ] Wire `baremetal` cleanly into evaluator, JIT stdlib bridge, validator, LSP, and capability checks.
- [ ] Add comprehensive unit, boundary, leak, and sandbox-denial tests (including Docker sandbox execution).
- [ ] Add concise functional-first typed examples under `examples/` using `import stdlib baremetal as bm`, `function main(): void`, and `main()` at the bottom.
- [ ] Update Markdown docs, HTML docs, `docs/stdlib/baremetal.md`, and embedded `nevaarize docs module baremetal`.
- [ ] Verify startup RSS and benchmark matrix show zero regression.

## Completion Criteria

- [ ] Handle-based virtual memory primitives and bounds/alignment-checked typed accessors pass all functional, boundary, and leak tests.
- [ ] CPU affinity, topology, page size, monotonic clock, and sandbox-safe `rlimit` queries pass tests.
- [ ] `eventfd`, `timerfd`, `signalfd`, `epoll`, and `sendfile`/`splice` primitives pass functional and error-handling tests.
- [ ] `baremetal` is cleanly wired across grammar registry, JIT bridge, evaluator, docs, and capability checks.
- [ ] Comprehensive tests, functional-first typed examples, and synchronized MD/HTML/`nevaarize docs` pass.
- [ ] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes with zero startup/RSS regression.

## Verification Evidence Contract

When G008 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: test counts, leak/boundary/capability test outcomes, startup and peak RSS metrics
- Task: final G008 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Timeline

- 2026-12-27T12:02:10+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-4 covering virtual memory and typed raw regions, CPU/scheduler/kernel introspection, kernel events and zero-copy I/O, and tests/examples/docs/benchmark gate.
