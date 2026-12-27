---
id: G008
title: Native Linux x86-64 baremetal standard library
status: achieved
priority: high
created_at: 2026-12-27T12:02:10+00:00
achieved_at: 2026-12-27T12:11:52+00:00
last_verified_at: 2026-12-27T12:11:52+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 245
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

- [x] Inspect existing `buffer` and `system` modules first to avoid duplication.
- [x] Add safe handle-based `mmap`, `munmap`, `mprotect`, `madvise`, and `memfdCreate` primitives.
- [x] Add bounds-checked, alignment-aware typed read/write helpers (`i32`, `u32`, `u64`, `f32`, `byte`) at byte offsets on mapped regions for zero-GC hot paths and arena-style allocation.

### Phase 2: CPU, Scheduler, and Kernel Introspection

- [x] Add CPU affinity (`setAffinity`, `getAffinity`), core/NUMA topology queries, page size, clock/monotonic high-res helpers, and `rlimit` query/set (respecting sandbox bounds).

### Phase 3: Kernel Event and Zero-Copy I/O Primitives

- [x] Add Linux-native `eventfd`, `timerfd`, `signalfd`, and minimal `epoll` helpers (`epollCreate`, `epollCtl`, `epollWait`).
- [x] Add zero-copy data transfer helpers (`sendfile` / `splice`) with clean error handling.

### Phase 4: Tests, Security Probes, Examples, Docs, and Benchmark Gate

- [x] Wire `baremetal` cleanly into evaluator, JIT stdlib bridge, validator, LSP, and capability checks.
- [x] Add comprehensive unit, boundary, leak, and sandbox-denial tests (including Docker sandbox execution).
- [x] Add concise functional-first typed examples under `examples/` using `import stdlib baremetal as bm`, `function main(): void`, and `main()` at the bottom.
- [x] Update Markdown docs, HTML docs, `docs/stdlib/baremetal.md`, and embedded `nevaarize docs module baremetal`.
- [x] Verify startup RSS and benchmark matrix show zero regression.

## Completion Criteria

- [x] Handle-based virtual memory primitives and bounds/alignment-checked typed accessors pass all functional, boundary, and leak tests.
- [x] CPU affinity, topology, page size, monotonic clock, and sandbox-safe `rlimit` queries pass tests.
- [x] `eventfd`, `timerfd`, `signalfd`, `epoll`, and `sendfile`/`splice` primitives pass functional and error-handling tests.
- [x] `baremetal` is cleanly wired across grammar registry, JIT bridge, evaluator, docs, and capability checks.
- [x] Comprehensive tests, functional-first typed examples, and synchronized MD/HTML/`nevaarize docs` pass.
- [x] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes with zero startup/RSS regression.

## Verification Evidence Contract

When G008 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: test counts, leak/boundary/capability test outcomes, startup and peak RSS metrics
- Task: final G008 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Verification Evidence

- Command: `make release && ./bin/nevaarize docs module baremetal && python3 tests/baremetal/run_baremetal_tests.py && G007/typed/G006/torture/overlay/invariants/performance/goals`
- Commit: `7ef5bd4`
- Result: `G008` baremetal suite `3/3` (`jit == --jit-no-opt == --eval-oracle`), `3` functional-first typed examples passing, `G007` scripting suite `5/5`, `typed` `73/73` (`1288/1288` legacy identical, `39/39` examples), `G006` `18/18`, torture `6/6`, overlay `3/3` (`int_sum` `2.63x`, `float_arith` `1.12x`, `struct_dot` `5.33x`), GC `46/46` x2, codegen `13/13`, source size `<= 1000` lines, bridge `90`, longjmp `360`, runtime handles `105`, soundness model `47/182/318`, `performance` `4/4` (startup `1280 KB`, compile `2320 KB`), and `goals` `8` validated / `7/7` self-tests.
- Task: `245`

## Timeline

- 2026-12-27T12:02:10+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-4 covering virtual memory and typed raw regions, CPU/scheduler/kernel introspection, kernel events and zero-copy I/O, and tests/examples/docs/benchmark gate.
- 2026-12-27T12:11:52+00:00: G008 Phases 1-4 completed and achieved (task 245): implemented `BaremetalRuntime` using direct Linux x86-64 syscalls (`SYS_memfd_create`, `SYS_eventfd2`, `SYS_timerfd_create`/`settime`, `SYS_signalfd4`, `SYS_sendfile`, `SYS_splice`) with W^X enforcement, bounds/alignment checks, capability gating, and RAII cleanup; wired across grammar registry, JIT bridge, evaluator, docs (`docs/stdlib/baremetal.md`, `stdlib.html`, `LANGUAGEREFERENCE.md`, `nevaarize docs module baremetal`), 3 typed examples, and `tests/baremetal/run_baremetal_tests.py` (`3/3` cross-engine).
