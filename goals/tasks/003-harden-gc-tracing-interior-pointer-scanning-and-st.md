---
id: "003"
title: "Harden GC tracing, interior pointer scanning, and stress mode"
type: "fix"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Fix] Harden GC tracing, interior pointer scanning, and stress mode

## Description
Harden GC tracing, interior pointer scanning, and stress mode

## Acceptance Criteria
- [x] Implementation completed
- [x] Tests green (zero mock theater)
- [x] Documentation updated

## Context / Notes
- Target files: `core/include/gc.hpp`, `core/src/jit.cpp`
- Verified `examples/concurrentStress.nva` release (3779 ms, down from 87512 ms) and 3x ASan+LSan runs + `examples/gcStress.nva` under STRESS_GC and ASan.
