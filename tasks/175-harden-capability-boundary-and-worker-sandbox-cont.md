---
id: "175"
title: "Harden capability boundary and worker sandbox contract"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Harden capability boundary and worker sandbox contract

## Description
Harden the runtime trust boundary for production harness workloads. Capability masks become monotonic: `NEVAARIZE_CAPABILITY_MASK` selects the startup mask and `harness.setCapabilities(mask)` can only clear bits, never raise them. Add per-job capability masks to `orchestrator` (`setCapabilities(handle, mask)`), scrub inherited parent environment variables down to a safe allowlist, set the child capability mask explicitly, and apply process-level child isolation (`PR_SET_NO_NEW_PRIVS`, dumpable disabled, controlled rlimits for core/no-file/file-size/CPU/memory, umask, extra fd closure, process-group kill). Apply the same environment scrubbing and basic hardening to `harness.runWorker` and `system.runProcess`.

## Acceptance Criteria
- [x] Capability mask is monotonic across JIT and evaluator paths: `setCapabilities` returns the effective mask and cannot re-enable dropped bits; startup `NEVAARIZE_CAPABILITY_MASK` remains supported
- [x] Orchestrator exposes per-job `setCapabilities(handle, mask)` returning effective job mask (subset of parent mask) or `-1` on invalid handle/state/negative mask; child receives effective mask through `NEVAARIZE_CAPABILITY_MASK` and cannot raise it
- [x] Orchestrator and worker processes inherit only safe environment allowlist entries plus explicit overrides and effective capability mask; reserved `NEVAARIZE_CAPABILITY_MASK` override is rejected
- [x] Child launch path applies `PR_SET_NO_NEW_PRIVS`, dumpable disabled, umask 077, core 0, bounded no-file/file-size/CPU/memory limits, extra fd closure, process-group timeout kill, and explicit execve environment
- [x] `harness.runWorker`, `orchestrator`, and `system.runProcess` tests cover monotonic masks, startup mask, env scrubbing, explicit overrides, child isolation flags, and failure paths
- [x] New deterministic `tests/sandbox/run_sandbox_tests.py` wired into `scripts/test.sh sandbox`, `all`, `verify`, and `help`; docs and embedded terminal docs updated with security contract and verification counts
- [x] Targeted sandbox/orchestrator/harness/adequacy/docs suites and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `tests/sandbox/run_sandbox_tests.py`: `8/8` checks passed across release/JIT, no-opt JIT, and evaluator modes covering monotonic capability clearing, startup mask ceiling, per-job masks, worker/orchestrator/runProcess environment scrubbing, explicit overrides, reserved mask rejection, `no_new_privs`, rlimit values, and documentation contract.
- `./scripts/test.sh orchestrator`: `17/17`; validator `42/42`; docs `68/68`; harness suite passed; adequacy `100/100`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Target files: `core/include/process_sandbox.hpp`, `core/include/runtime_policy.hpp`, `core/stdlib/include/harness.hpp`, `core/stdlib/include/orchestrator.hpp`, `core/stdlib/src/harness.cpp`, `core/stdlib/src/orchestrator.cpp`, `core/stdlib/src/system.cpp`, `core/src/grammar_registry.cpp`, `core/src/evaluator.cpp`, `core/src/jit/jit_expr.cpp`, `core/src/jit/jit_orchestrator_bridge.cpp`, tests, docs
- Deployment caveat retained: cgroups and Linux namespaces are supplied by the outer systemd/container sandbox because unprivileged Nevaarize workers cannot assume `CAP_SYS_ADMIN`; document the systemd/container deployment contract explicitly.
