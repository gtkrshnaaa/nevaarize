---
id: "212"
title: "Fix orchestrator stdio integrity and concurrent job pumping"
type: "fix"
status: "done"
created_at: "2026-12-24"
updated_at: "2026-12-24"
---

# [Fix] Fix orchestrator stdio integrity and concurrent job pumping

## Description
Repair orchestrator stdout and stderr pipe integrity for external and Nevaarize children and pump concurrent jobs so waiting on one job cannot starve another.

## Acceptance Criteria
- [x] Create orchestrator child stdout and stderr pipes as blocking pipes and set only parent read descriptors nonblocking
- [x] Retry transient `EAGAIN` and `EWOULDBLOCK` writes in console and harness output paths instead of silently dropping bytes
- [x] Pump active peer jobs during wait, status, and cancel paths without lock-order deadlock
- [x] Add regressions for fast external stdout and stderr writers, Nevaarize child writer, `system.runProcess`, `harness.runWorker`, concurrent starvation, and durable job API burst output
- [x] Pass orchestrator and product suites in the resource-capped Docker sandbox
- [x] Document blocking child stdio and peer pumping behavior

## Implementation Summary
- Changed orchestrator child pipes to blocking pipes and moved nonblocking mode to parent read descriptors only.
- Hardened console stream and harness write loops to wait and retry on transient nonblocking writes.
- Added `OrchestratorRuntime::pumpPeers` with ordered `try_lock` pumping and changed wait, status, and cancel paths to prevent cross-job pipe starvation.
- Extended `tests/orchestrator/fixtures/core.nva` with fast external stdout and stderr, Nevaarize child output, runProcess, runWorker, and concurrent job regressions.
- Added durable job API burst output regression covering 185000 bytes across pipe capacity.

## Verification Evidence
- `./scripts/test.sh orchestrator` passed `17/17` checks across release, no-opt, evaluator, grammar, and verify-jit modes.
- `./scripts/test.sh product` passed `35/35` end-to-end checks including new burst-output preservation check.
- Commits: `3913a07`, `09899ab`.

## Context / Notes
- Target files: `core/stdlib/src/orchestrator.cpp`, `core/stdlib/src/orchestrator_io.cpp`, `core/stdlib/include/orchestrator.hpp`, `core/include/console.hpp`, `core/stdlib/src/harness.cpp`, orchestrator and product tests, `docs/stdlib/orchestrator.md`.
- Dependencies: None
