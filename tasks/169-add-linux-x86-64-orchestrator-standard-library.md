---
id: "169"
title: "Add Linux x86-64 orchestrator standard library"
type: "feature"
status: "done"
created_at: "2026-12-17"
updated_at: "2026-12-17"
---

# [Feature] Add Linux x86-64 orchestrator standard library

## Description
Add a Linux x86-64 native orchestrator standard library module (`orchestrator`) for supervised process/job lifecycle management, signals and graceful shutdown, bounded stdout/stderr streaming capture, timeouts and cancellation tokens, environment/cwd configuration, and per-job plus runtime health reporting. Keep the existing language syntax unchanged and reuse existing capability, policy, and cancellation primitives.

## Acceptance Criteria
- [x] Native `orchestrator` stdlib runtime provides job builder configuration (`create`, `setCwd`, `setEnv`, `setTimeout`, `setMaxOutputBytes`, `setCancelToken`, `start`), status/wait/streaming (`status`, `wait`, `readStdout`, `readStderr`), lifecycle control (`signal`, `cancel`, `close`), and reporting (`activeCount`, `health`) with fail-closed validation, bounded resources, process-group signaling, and reaping
- [x] Module is wired through the grammar validator registry, JIT stdlib dispatch and bridges, reference evaluator, stdlib headers/build, and unknown modules/methods reject cleanly across layers
- [x] Deterministic tests cover happy paths, child failures, timeouts, cancellation including sync cancel tokens, signals and graceful shutdown, bounded output truncation, env/cwd configuration, malformed arguments/handles, health/status maps, and JIT/no-opt/evaluator parity
- [x] Documentation added under `docs/stdlib/` plus README and internals verification notes with contracts, limits, security/capability behavior, and examples
- [x] Targeted orchestrator, validator, golden/negative/torture, and full `./scripts/test.sh verify` pass in the resource-capped Docker sandbox
- [x] Work committed atomically with task references, task closed via task-helper, and completed work pushed to `devv` and `main`

## Context / Notes
- Target files: `core/stdlib/include/orchestrator.hpp`, `core/stdlib/src/orchestrator.cpp`, `core/src/jit/jit_orchestrator_bridge.cpp`, `core/src/jit/jit_expr.cpp`, `core/include/jit_internal.hpp`, `core/src/evaluator.cpp`, `core/src/grammar_registry.cpp`, `tests/orchestrator/`, `scripts/test.sh`, `docs/stdlib/`, `docs/internals/`
- Preserve Linux x86-64-v2 baseline, C++26 stdlib plus allowlisted POSIX/Linux headers only, zero external dependencies, static release binary, low RAM/CPU overhead, strict IEEE-754 defaults, and existing syntax.
- Process spawning and cwd are capability-gated by harness FS read/write bits; env overrides require `CAP_ENV`. Jobs are bounded by `NEVAARIZE_ORCHESTRATOR_MAX_JOBS`, `NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES`, `NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS`, and `NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS`.
- All builds, tests, and benchmarks execute inside Docker via `./scripts/test.sh` with dynamic 50 percent free CPU/RAM caps. No host root execution, no emojis, no em dashes.
- Final evidence: `tests/orchestrator/run_orchestrator_tests.py` passes `17/17` checks (grammar, release, no-opt JIT, evaluator oracle, policy, capability, `--verify-jit`); validator suite passes `42/42`; full `./scripts/test.sh verify` passed with golden/negative/torture across release, stress-GC, ASan/LSan, and UBSan, adequacy `100/100`, engine stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants `84` guarded bridge entrypoints / `239` raise paths / `105` handle checks / soundness model `47` states and `182` transitions with `318` invariants, examples `1266/1266` across release/stress-GC/ASan/UBSan, and Valgrind, resolver, adversarial, fuzz, dependency, and sanitizer build gates green.
