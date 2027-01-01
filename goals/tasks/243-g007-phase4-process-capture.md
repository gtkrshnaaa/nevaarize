---
id: "243"
title: "G007 Phase 4: Process capture ergonomics in system stdlib"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G007 Phase 4: Process capture ergonomics in system stdlib

## Description
Add `sys.capture(program, argsArray, timeoutMs)` as a concise, sandbox-preserving wrapper over `SystemRuntime::runProcess(program, args, "", timeoutMs)` returning `{ exitCode, stdout, stderr, timedOut }`.

## Acceptance Criteria
- [x] Wire `sys.capture` into `jit_internal.hpp`, `jit_system_bridge.cpp`, `jit_expr_part07.inc`, and `evaluator_part02.inc` reusing `jit_sys_run_process` / `SystemRuntime::runProcess`
- [x] Verify exit code, stdout, stderr, and timeout handling with JIT and `--eval-oracle` parity inside Docker
