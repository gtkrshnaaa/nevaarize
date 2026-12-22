# Engine Stability Contract

This document defines what "stable" means for the Nevaarize engine on the supported Linux x86-64-v2 contract, and how the repository proves it.

## 1. Terms

- **Soundness / semantic preservation**: for a valid program, the optimized JIT, no-opt JIT, and reference evaluator agree on observable output, and runtime behavior follows the language contract.
- **Computational adequacy / universality**: the engine realizes the full language semantics, including universal computation witnesses and the complete runnable example corpus, rather than silently skipping valid constructs.
- **Resource-bounded failure containment**: when a program exhausts memory, call depth, parser depth, handle limits, or HTTP limits, the engine either raises a catchable language error or returns a documented policy result. It must not crash or corrupt memory.
- **Engine stability**: a valid program succeeds and produces expected output when resources are available; an invalid program fails cleanly with a diagnostic; a resource failure is deterministic or catchable; and none of these paths emits an engine-fault condition.

## 2. Engine Fault Definition

The stability gate classifies these outcomes as engine faults and fails immediately:

- Process termination by signal or shell-style signal exit (exit code 128 or higher).
- Panic or trap output such as `[Nevaarize Core Panic]`, `Fatal Runtime Error`, `Fatal hardware trap`, `Segmentation fault`, `Bus error`, `Illegal instruction`, or `terminate called`.
- Sanitizer findings from AddressSanitizer, LeakSanitizer, UndefinedBehaviorSanitizer, or ThreadSanitizer.
- GC invariant violations (`NEVAARIZE_GC_VERIFY=1`), JIT verifier failures, or differential mismatch across execution modes.
- Timeout while executing a valid fixture or a bounded resource check.

User errors and resource exhaustion are not engine faults when they produce a normal diagnostic or a catchable error without any fault marker.

## 3. Stability Clusters

The single test entrypoint is `tests/stability/run_stability.py`. It runs ten clusters and requires all checks to pass.

| Cluster | Fixtures and checks | What it proves |
|:---|:---|:---|
| `valid-semantic-parity` | `tests/stability/fixtures/valid/` plus Rule 110 and Brainfuck universality witnesses across optimized JIT, no-opt JIT, and evaluator oracle, exact stdout parity, `--verify-jit` metadata checks | Valid programs succeed without engine faults and keep identical semantics across every execution path |
| `user-error-isolation` | `tests/stability/fixtures/invalid/` cases for undefined variables, syntax errors, missing imports, uncaught throws, and division by zero on release, stress-GC, ASan, and UBSan binaries | User mistakes produce clean nonzero diagnostics (1..127), never crashes, signals, or sanitizer leaks |
| `resource-contract` | Catchable OOM and low-memory liveness fixtures across release, no-opt, stress-GC, ASan, and UBSan; release plus stress-GC failure injection; parser/call-depth/JSON/buffer/handle/OOM policy fixtures | Memory and policy exhaustion become catchable or deterministic policy outcomes without engine failure or leaked C++ stack allocations |
| `stress-and-sanitizers` | All valid fixtures under stress-GC with `NEVAARIZE_GC_VERIFY=1`, ASan with leak detection, and UBSan | GC rooting, collection, and memory-safety invariants hold on normal and allocation-churn programs |
| `fail-closed-hardening` | Malformed value/type, malformed handle, and invalid state fixtures across release, no-opt JIT, stress-GC, ASan, and UBSan | Runtime helpers reject malformed inputs and invalid states without crashes, leaks, or sanitizer findings |
| `allocation-fault-injection` | Debug-only `NEVAARIZE_FAIL_ALLOC_AT` sweep across stability fixtures under ASan/LSan plus stress-GC and release-ignores-injection checks | Every injected allocation failure yields success, catchable OOM, or clean user error with no leak or engine fault |
| `full-grammar-matrix` | Six grammar/stdlib matrix programs across release, stress-GC, ASan, and UBSan with three-mode parity on release and JIT/no-opt parity on sanitizers | Parser statement/expression families, operators, declarations, imports, async, containers, networking, and stdlib modules stay semantically aligned |
| `bounded-soak-and-memory` | Mixed-lifetime allocation/json/buffer/view/stream/async soak under a hard GC memory budget on release, no-opt, stress-GC, and ASan with peak RSS bound | Long-lived mixed allocation lifetimes stay bounded and leak-free without exceeding memory ceilings |
| `differential-parity` | 250 seeded synthesized programs checked against Python oracle, no-opt JIT, evaluator oracle, and IR optimizer path | No miscompilation or semantic divergence on randomized programs; full `verify` expands this to 10,000 |
| `regression-and-backend` | Golden/negative/torture baseline suites and the HTTP backend hardening gate | Existing language and service contracts remain intact |

Run the gate directly inside the sandbox:

```bash
./scripts/test.sh stability
```

The same cluster runner is executed inside `./scripts/test.sh verify` after sanitizer and failure-injection gates. The full verification pipeline additionally runs `1,266/1,266` examples under stress-GC, ASan/LSan, and UBSan, Valgrind leak checks, the `tests/concurrency/run_tsan.py` async/sync/HTTP/resolver TSan suite, seeded fuzz targets, resolver tests, mechanical GC/codegen/bridge/runtime-handle audits, the executable soundness model checker, and the computational adequacy `100/100` score.

## 4. Current Evidence

At the completion of task 204:

- `./scripts/test.sh stability` passes `134/134` checks across all ten clusters: valid parity `48/48`, user-error isolation `20/20`, resource contract `18/18`, stress/sanitizers `24/24`, fail-closed hardening `15/15`, allocation fault injection `1/1`, full-grammar matrix `4/4`, bounded soak `1/1`, differential parity `1/1`, and regression/backend `2/2`.
- Realtime smart resource limits are verified by `tests/resources/run_resource_budget_tests.py` (`22/22` checks): cgroup v2/v1 limits ignore host meminfo, host fallback uses `MemAvailable`, PSI pressure tightens derived caps, idle headroom restores them, explicit env and zero semantics remain exact, smart-off restores legacy defaults, stale probes retain last valid limits, and HTTP connection and active-body saturation return `503`.
- Longjmp error paths were audited mechanically: `tests/invariants/audit_bridge_error_paths.py` checks `298` direct raise/fail/throw sites across runtime, stdlib, system, crypto, orchestrator, and JSON parser code and confirms no heap-owning locals, lock guards, or active catch frames are live at direct raise points. String/vector/IO/crypto/JSON/async-clone error paths were rewritten to validate or release resources before raising.
- Deterministic allocation fault injection (`NEVAARIZE_FAIL_ALLOC_AT`) is compiled only under `DEBUG` and swept under ASan/LSan in `tests/stability/run_fault_injection.py`, including the bridge hardening torture fixture for scoped try-allocation OOM cleanup; release builds ignore it.
- Generative coverage now includes the expanded structured JIT fuzzer, broader differential expressions, and `tests/fuzz/run_grammar_matrix.py` (`24/24` checks across six feature groups and execution modes).
- ThreadSanitizer concurrency coverage now runs `tests/concurrency/run_tsan.py` with six checks: async/sync primitives, HTTP loopback client/server concurrency, async error/cloning, existing async concurrency/torture fixtures, and the full resolver suite under TSan. The gate exposed and fixed a data race on HTTP server listener shutdown; `HTTPServer::serverSocket_` is atomic and `stop()` joins the accept loop after detaching the listener.
- Bounded memory soak runs `tests/stability/run_soak.py`: mixed-lifetime allocation churn under a `4 MiB` GC budget and native RSS bound on release/no-opt/stress-GC/ASan passes `4/4`.
- Runtime helpers fail closed: `tests/invariants/audit_runtime_handles.py` checks `105` fail-closed invariants; `tests/invariants/check_soundness_model.py` explores `47` states and verifies `318` state/structural invariants; malformed value/handle/state fixtures pass across release, no-opt, stress-GC, ASan, and UBSan.
- `./scripts/test.sh verify` passes with adequacy `100/100`, resource budget `22/22`, backend `32/32`, failure injection `10/10` plus ASan `4/4`, differential `10000/10000`, TSan `6/6`, and all sanitizer, fuzz, Valgrind, and example-corpus gates green.

The semi-formal model and proof-obligation mapping are in [Core Soundness and Stability Model](./soundness-model.md).

## 5. Non-Claims and Boundaries

- This is empirical verification plus bounded state-machine model checking, mechanical source audits, differential checking, sanitizers, fuzzing, and stress execution. It is not a mechanized formal proof against every possible compiler or runtime defect, kernel bug, or hardware fault.
- The supported execution contract is Linux x86-64-v2 with the static release binary. Resource guarantees apply within the configured policy limits.
- Resource-budget checks target the JIT release, stress-GC, ASan, and UBSan binaries. `--eval-oracle` is the reference semantics oracle used for differential and parity checks, not the production resource-budget path.
- A valid program that intentionally exceeds configured limits or the available machine memory/CPU is expected to fail cleanly with a resource error; stability means that failure belongs to the resource or user-error boundary, not the engine.
