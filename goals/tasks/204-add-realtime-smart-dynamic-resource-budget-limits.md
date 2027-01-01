---
id: "204"
title: "Add realtime smart dynamic resource budget limits"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Add realtime smart dynamic resource budget limits

## Description
Add realtime smart dynamic resource budget limits

## Acceptance Criteria
- [x] Add one realtime resource budget for derived capacity defaults
- [x] Detect cgroup v2/v1 limits and fall back to host headroom only when uncapped
- [x] Refresh resource metrics periodically with fast shrink and smooth expansion
- [x] Preserve explicit env overrides, zero semantics, and smart-off legacy defaults
- [x] Integrate GC, HTTP, async queue, buffer, handle, harness, orchestrator, and job store limits
- [x] Add HTTP 503 connection and active body admission plus observability
- [x] Add deterministic cgroup/host/PSI/override/realtime/stale behavior tests
- [x] Keep zero external dependencies and zero grammar changes
- [x] Pass full `./scripts/test.sh verify` with performance and resource gates green
- [x] Document behavior and close verification evidence

## Implementation Summary
- Added `core/include/resource_env.hpp`, `resource_probe.hpp`, `resource_budget.hpp`, plus `core/src/resource_probe.cpp` and `resource_budget.cpp`. Commit `dd73761`.
- Probe reads cgroup v2 `memory.max`, `memory.current`, `memory.stat`, `cpu.max` and v1 memory/cpu quota files, walking `/proc/self/cgroup` ancestors for nested limits. Finite cgroup limits ignore host `/proc/meminfo`; host fallback reads `MemAvailable`, CPU quota/affinity, and optional `/proc/pressure/memory` and `cpu`.
- Budget computes realtime headroom using available memory plus current process RSS, 80 percent process budget target, 90 percent GC share, PSI pressure factors, and calibrated floors/ceilings and per-unit models. Refresh defaults to 500 ms, caches atomics, shrinks immediately, restores smoothly, and retains last valid limits with stale state on probe failure.
- `runtime_policy.hpp` now delegates capacity limits to `ResourceBudget`; `system.setEnv` refreshes immediately. Explicit env values override exact values, `0` preserves documented unlimited/disabled semantics, and `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults. `NEVAARIZE_RESOURCE_LOG=1` emits startup diagnostics and `http.Stats` exposes effective limits and budget source/stale state.
- Integrated dynamic limits in GC byte budget refresh with catchable OOM, HTTP server connections/body/active body byte reservation/workers with 503 admission, HTTP client response body, async thread pool queue, buffer byte caps, handle caps, harness line/job caps, orchestrator job cap, durable job store concurrency/queue, and worker memory limits. Commits `fbbbc02` and `dadf245`.
- Added `tests/resources/run_resource_budget_tests.py` and fixtures covering 22 checks; wired into `./scripts/test.sh resources`, `all`, and `verify`. Commit `b412284`.
- Updated README, stdlib docs, internals contracts, embedded docs, and static HTML docs. Commit `ea03629`.

## Verification Evidence
- `./scripts/test.sh verify` passed with `VERIFY_RC=0` and `[OK] Full verification pipeline passed.`
- Resource budget suite passed `22/22` on release and `22/22` again on ASan/LSan with leak detection.
- Docs checks passed `68/68`; language hygiene passed `3/3`; performance benchmark contract passed `4/4`; adequacy `100/100`; backend `32/32`; stability `134/134`; failure injection `10/10` plus ASan `4/4`; TSan `6/6`.
- Golden/negative/torture passed across release, stress-GC, ASan/LSan, and UBSan; examples passed `1266/1266` under release, stress-GC, ASan/LSan, and UBSan; differential `10000/10000`; invariant audits passed.
- Same-sandbox alternating benchmark runs against baseline `01c7945` kept Double Arith about `2.0B` ops/sec, Array Push about `854M` to `868M` ops/sec, and GC Churn about `7.0M` to `7.1M` ops/sec in both binaries within run-to-run noise. Startup probe stayed `1912 KB` RSS and verified benchmark peak RSS stayed `26024 KB`, within existing ceilings.

## Context / Notes
- Target files: `core/include/resource_*.hpp`, `core/src/resource_*.cpp`, `core/include/runtime_policy.hpp`, `core/include/gc.hpp`, `core/stdlib/src/http.cpp`, `core/stdlib/include/http.hpp`, `core/include/threadPool.hpp`, `core/stdlib/src/buffer.cpp`, `core/stdlib/src/harness.cpp`, `core/stdlib/src/orchestrator.cpp`, `core/stdlib/src/job_store.cpp`, `tests/resources/*`, documentation files.
- Dependencies: None.
