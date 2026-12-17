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

The single test entrypoint is `tests/stability/run_stability.py`. It runs six clusters and requires all checks to pass.

| Cluster | Fixtures and checks | What it proves |
|:---|:---|:---|
| `valid-semantic-parity` | `tests/stability/fixtures/valid/` plus Rule 110 and Brainfuck universality witnesses across optimized JIT, no-opt JIT, and evaluator oracle, exact stdout parity, `--verify-jit` metadata checks | Valid programs succeed without engine faults and keep identical semantics across every execution path |
| `user-error-isolation` | `tests/stability/fixtures/invalid/` cases for undefined variables, syntax errors, missing imports, uncaught throws, and division by zero on release, stress-GC, ASan, and UBSan binaries | User mistakes produce clean nonzero diagnostics (1..127), never crashes, signals, or sanitizer leaks |
| `resource-contract` | Catchable OOM and low-memory liveness fixtures across release, no-opt, stress-GC, ASan, and UBSan; release plus stress-GC failure injection; parser/call-depth/JSON/buffer/handle/OOM policy fixtures | Memory and policy exhaustion become catchable or deterministic policy outcomes without engine failure or leaked C++ stack allocations |
| `stress-and-sanitizers` | All valid fixtures under stress-GC with `NEVAARIZE_GC_VERIFY=1`, ASan with leak detection, and UBSan | GC rooting, collection, and memory-safety invariants hold on normal and allocation-churn programs |
| `differential-parity` | 250 seeded synthesized programs checked against Python oracle, no-opt JIT, evaluator oracle, and IR optimizer path | No miscompilation or semantic divergence on randomized programs; full `verify` expands this to 10,000 |
| `regression-and-backend` | Golden/negative/torture baseline suites and the HTTP backend hardening gate | Existing language and service contracts remain intact |

Run the gate directly inside the sandbox:

```bash
./scripts/test.sh stability
```

The same cluster runner is executed inside `./scripts/test.sh verify` after sanitizer and failure-injection gates. The full verification pipeline additionally runs `1,266/1,266` examples under stress-GC, ASan/LSan, and UBSan, Valgrind leak checks, TSan concurrency checks, seeded fuzz targets, resolver tests, mechanical GC/codegen/bridge invariants, and the computational adequacy `100/100` score.

## 4. Current Evidence

At the completion of task 166:

- `./scripts/test.sh stability` passes `81/81` checks across all six clusters.
- The gate previously exposed a real engine leak on the tensor shape-mismatch error path: a temporary `std::string` was live when the runtime longjmped to a Nevaarize catch handler. The tensor shape error formatter and array-index overflow error path now format into stack buffers before raising, so caught user errors are leak-free under LeakSanitizer.
- `./scripts/test.sh verify` passes with adequacy `100/100`, backend `26/26`, failure injection `10/10` plus ASan `4/4`, differential `10000/10000`, and all sanitizer, fuzz, Valgrind, and TSan gates green.

## 5. Non-Claims and Boundaries

- This is empirical verification through deterministic tests, differential checking, sanitizers, fuzzing, invariants, and stress execution. It is not a mechanized formal proof against every possible compiler or runtime defect, kernel bug, or hardware fault.
- The supported execution contract is Linux x86-64-v2 with the static release binary. Resource guarantees apply within the configured policy limits.
- Resource-budget checks target the JIT release, stress-GC, ASan, and UBSan binaries. `--eval-oracle` is the reference semantics oracle used for differential and parity checks, not the production resource-budget path.
- A valid program that intentionally exceeds configured limits or the available machine memory/CPU is expected to fail cleanly with a resource error; stability means that failure belongs to the resource or user-error boundary, not the engine.
