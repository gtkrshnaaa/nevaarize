---
id: "203"
title: "Run third full engine audit and fix verified findings"
type: "audit"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Audit] Run third full engine audit and fix verified findings

## Description
Run third full engine audit and fix verified findings

## Acceptance Criteria
- [x] Fix counted-loop fast-path statement ordering for array push and string append
- [x] Harden JIT bridge, orchestrator bridge, system bridge, and JSON parser OOM error paths against longjmp leaks
- [x] Add overflow guards for AI tensor initialization and embedding dimensions
- [x] Add ISO-8601 time parse/format parity helpers in the reference evaluator
- [x] Prevent bounded async queue deadlock when workers submit tasks
- [x] Extend mechanical bridge audits and allocation fault-injection coverage
- [x] Rebuild and pass `./scripts/test.sh verify` in the Docker sandbox
- [x] Update documentation metrics and close task evidence

## Findings and Fixes
- Counted fast loops could reorder counter increments before dependent array-push or string-append operations. `core/src/jit/jit_stmt.cpp` now enforces push-before-increment ordering and requires generic RHS counter references before advancing the counter. Regression: `tests/torture/fast_loop_order_torture.nva`. Commit `1eaf93f`.
- Reference evaluator lacked ISO-8601 helpers used by stdlib fixtures and AI tensor constructors did not guard dimension overflow. `core/stdlib/src/time.cpp` now exposes `parseIso8601`/`formatIso8601`; `core/stdlib/src/ai.cpp` validates Xavier/He/Embedding dimensions. Commit `6f19922`.
- Bridge direct raises could execute with heap-owning C++ locals during OOM unwinding. `jit_stdlib_bridge.cpp`, `jit_system_bridge.cpp`, `jit_orchestrator_bridge.cpp`, and `jit_json_parser.cpp` now use scoped try-allocation helpers and raise after local destruction. Regression fixture: `tests/torture/bridge_hardening_torture.nva`; allocation fault-injection sweep covers the fixture. Commit `6db1006`.
- Bounded async worker queues could deadlock when worker tasks submit child tasks. `core/include/threadPool.hpp` now uses deadlock relief in worker context instead of blocking on the full queue. Regression: `tests/torture/async_bounded_queue_torture.nva`. Commit `4e4c209`.
- Mechanical audits now include the orchestrator bridge in GC guard coverage (`tests/invariants/audit_gc_bridges.py`) and the JSON parser in longjmp error-path coverage with namespace/class scopes excluded from stack-local tracking (`tests/invariants/audit_bridge_error_paths.py`). Commits `2cb6c8d` and `d453a20`.

## Verification Evidence
- Full `./scripts/test.sh verify` passed inside the Docker sandbox with exit code 0 (`VERIFY_RC=0`, `[OK] Full verification pipeline passed.`).
- Mechanical audits passed: `81` guarded GC bridge entrypoints, `298` longjmp error-path raise sites including JSON parser coverage, and `105` runtime handle invariants.
- Stability gate passed `134/134` clustered checks; failure injection passed `10/10` release/stress-GC checks and `4/4` ASan checks, including the bridge hardening fixture sweep.
- Example corpus passed `1266/1266` under release, stress-GC, ASan/LSan, and UBSan; TSan concurrency gate passed `6/6`; adequacy remained `100/100`.
- `./scripts/test.sh docs` passed `68/68` docs checks and `3/3` language hygiene checks after metric updates.

## Context / Notes
- Target files: `core/src/jit/jit_stmt.cpp`, `core/src/jit/jit_stdlib_bridge.cpp`, `core/src/jit/jit_system_bridge.cpp`, `core/src/jit/jit_orchestrator_bridge.cpp`, `core/src/jit/jit_json_parser.cpp`, `core/include/threadPool.hpp`, `core/stdlib/src/time.cpp`, `core/stdlib/src/ai.cpp`, `tests/invariants/audit_gc_bridges.py`, `tests/invariants/audit_bridge_error_paths.py`, `tests/stability/run_fault_injection.py`.
- Dependencies: None.
