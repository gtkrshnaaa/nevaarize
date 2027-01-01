---
id: "199"
title: "Guard evaluator recursion against native stack exhaustion"
type: "fix"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Fix] Guard evaluator recursion against native stack exhaustion

## Description
Guard evaluator recursion against native stack exhaustion

## Acceptance Criteria
- [x] Evaluator computes native stack guard boundary from pthread stack attributes
- [x] invokeFunction fails closed with catchable Maximum call stack depth exceeded before hardware trap
- [x] Deep-recursion torture under --eval-oracle exits cleanly without SIGSEGV
- [x] Build and parity smoke checks pass

## Verification Evidence
- `Evaluator` constructor derives `stackGuardLow` from `pthread_getattr_np` and `invokeFunction` checks frame address against it.
- `NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH=2048 ./bin/nevaarize --eval-oracle tests/torture/recursion_and_async_torture.nva` exits 1 with `Runtime error: Maximum call stack depth exceeded` instead of aborting.
- Default oracle run on the same deep-recursion fixture also exits cleanly with the same controlled error.

## Context / Notes
- Target files: core/include/evaluator.hpp, core/src/evaluator.cpp
- Dependencies: None
