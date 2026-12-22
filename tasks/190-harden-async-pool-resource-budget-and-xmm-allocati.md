---
id: "190"
title: "Harden async pool, resource budget, and XMM allocation"
type: "fix"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Fix] Harden async pool, resource budget, and XMM allocation

## Description
Harden async pool, resource budget, and XMM allocation

## Acceptance Criteria
- [x] XMM allocation returns explicit success/failure with no silent scratch fallback
- [x] ThreadPool starts lazily, sizes workers from availableCpuCount, and removes promise/shared_future per task
- [x] Nested await deadlock is relieved by bounded overflow workers while queued work exists
- [x] Tensor and AI matmul use shared budgeted worker pool instead of per-call std::thread spawns
- [x] Nested await regression fixture passes and golden/negative/torture suites stay green

## Verification Evidence
- `allocateXMMReg(X64Reg&)` replaces sentinel fallback; all seven call sites handle allocation failure.
- `ThreadPool` uses lazy CPU-budget worker startup, custom JITTask completion state, and bounded overflow workers triggered before blocking awaits.
- `runParallelJobs` routes tensor `matmul_blocked` and AI `simdMatMul` through the shared pool with `availableCpuCount()` budget.
- `07-nested-await-progress.nva` passes with output 256 (16 concurrent parent/child awaits, previously deadlock-prone); golden 9/9, negative 9/9, torture 6/6 passed.

## Context / Notes
- Target files: core/include/threadPool.hpp, core/src/jit/jit_runtime.cpp, core/include/jit.hpp, core/src/jit/jit_compiler.cpp, core/src/jit/jit_stmt.cpp, core/src/tensor.cpp, core/stdlib/src/ai.cpp
- Dependencies: None
