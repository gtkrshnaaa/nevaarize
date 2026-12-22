---
id: "194"
title: "Scale stdlib with runtime SIMD, epoll HTTP, and sharded handles"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Scale stdlib with runtime SIMD, epoll HTTP, and sharded handles

## Description
Scale stdlib with runtime SIMD, epoll HTTP, and sharded handles

## Acceptance Criteria
- [x] Tensor and AI matmul use runtime-dispatched AVX2 row kernels with scalar fallback
- [x] HTTP idle keep-alive handling uses Linux epoll descriptor registry without O(n) poll rebuild or O(n^2) matching
- [x] epoll header is explicitly allowlisted in dependency policy and documented
- [x] Async task, sync, buffer, view, and file handle registries use striped locks with atomic slot limits
- [x] Backend, product, stdlib, sandbox, validator, AI example, and core suites pass

## Verification Evidence
- Tensor `matmul_blocked` and AI `simdMatMul` moved to shared budgeted worker pool in task 190 and now dispatch `target("avx2")` row kernels through `hasSIMD(SIMDLevel::AVX2)` with scalar fallback; `examples/aiModelTest.nva` passed inference verification.
- HTTP `acceptLoop` uses `epoll_create1`, `epoll_wait`, and fd-keyed `idleConnections_` map; `scheduleIdle` arms descriptors directly; `stop()` drains epoll state cleanly. Docker backend passed 32/32 and product passed 33/33.
- `core/include/shardedMutex.hpp` provides 64-stripe locking; async task registry, SyncRuntime, BufferManager, TextViewManager, and SystemRuntime use stripe locks plus atomic slot accounting.
- Dependency policy allowlists `sys/epoll.h` with documentation update; build dependency policy passed.
- Docker stdlib 10/10 + JSON property 2/2, sandbox 8/8, validator 43/43, golden/negative/torture 26/26 under GC verify all passed.

## Context / Notes
- Target files: core/stdlib/src/http.cpp, core/stdlib/include/http.hpp, core/include/shardedMutex.hpp, core/src/jit/jit_runtime.cpp, core/stdlib/src/sync.cpp, core/stdlib/src/buffer.cpp, core/stdlib/src/views.cpp, core/stdlib/src/system.cpp, core/src/tensor.cpp, core/stdlib/src/ai.cpp, scripts/dependency_policy/rules.py
- Dependencies: None
