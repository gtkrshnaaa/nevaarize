---
id: "008"
title: "Implement general register spilling, dynamic stack safety, and async shared-heap reclamation"
type: "feat"
status: "in-progress"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Feat] Implement general register spilling, dynamic stack safety, and async shared-heap reclamation

## Description
Eliminate the remaining hard scalability ceilings in `SG-2` and `SG-3` (Phase 2.1 and 2.4 of `docs/internals/testing-and-hardening-plan.md`):
1. Replace the silent `return X64Reg::RAX; // Out of registers` fallback in `JIT::allocateReg()` with deterministic stack-slot spilling/reloading (or spill-aware `JITValue` / scratch register eviction) so arbitrarily nested expressions, structs, arrays, maps, and calls with >14 concurrently live values compile and execute without register aliasing corruption.
2. Add an explicit runtime recursion-depth / stack-headroom guard that scales safely with host `RLIMIT_STACK` (instead of a small arbitrary fixed ceiling) while still throwing a catchable `Maximum call stack depth exceeded` runtime exception before OS stack overflow.
3. Make cross-thread async payloads (`SharedMemoryRegion` / `JITTask`) reclaimable: clone completed `await` results back into the caller's thread-local `jitGC` and free per-task shared blocks when `JITTask` completes/frees so high-volume async fan-out does not leak memory monotonically.

## Acceptance Criteria
- [ ] `JIT::allocateReg()` / `JITValue` supports deterministic register spilling and reloading with zero silent `RAX` collision fallback
- [ ] `tests/torture/register_pressure_torture.nva` tests deep non-binary expressions (nested calls, struct init, array/map literals, >16 live values) and passes under release, stress-gc, and ASan
- [ ] Cross-thread async task shared memory is reclaimed on task completion/await/free without leaks under ASan/LSan and high-iteration async torture
- [ ] Recursion depth guard respects safe dynamic stack headroom and preserves `tests/negative/08_stack_depth_guard.nva`
- [ ] All suites (`golden`, `negative`, `torture`) and `diff_runner.py` pass inside Docker sandbox

## Context / Notes
- Target files: `core/include/jit.hpp`, `core/include/gc.hpp`, `core/src/jit.cpp`, `tests/torture/register_pressure_torture.nva`, `tests/torture/recursion_and_async_torture.nva`
- Dependencies: None (blocks `010`, `012`)
