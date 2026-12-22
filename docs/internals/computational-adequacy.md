# Computational Adequacy Remediation and Verification

This document records the remediation of the C++ engine and standard library audit and the verification gates that demonstrate resource-bounded computational completeness.

## Correctness and Safety Remediation

1. Conversions: `int()`, `float()`, and `str()` now perform real parsing, formatting, bounds checks, IEEE float handling, and catchable runtime errors in both JIT and evaluator paths. Boolean values carry the dedicated tag `2`.
2. Memory safety: GC headers use 64-bit payload sizes, all 15 GPRs plus the full active stack are scanned, allocations are checked for overflow and failure, and tracked allocations replace untracked fallback `malloc`/`calloc` paths.
3. Async lifetime: shared memory uses exact-size on-demand blocks instead of a fixed 64 MiB reservation, async cloning preserves cyclic object graphs with an identity memo table, task arenas are reclaimed on await or `async.free`, and result cloning is binary-safe.
4. Maps: keys carry explicit type tags on insertion and lookup, numeric cross-type equality matches the evaluator, strings hash and compare by byte length including embedded NUL, and tombstones/resizes preserve key metadata.
5. Evaluator oracle: the reference evaluator covers all AST statement and expression nodes, `await`, conversions, container methods, string instance methods, module namespaces, system/net/sync/buffer/harness/JSON/AI operations, and imported files.
6. Capabilities and process sandbox: a single monotonic runtime gate covers `io`, JSON/CSV/claw/AI file paths, `system`, `net`, HTTP creation and routing, `harness.listenUnix`, environment access, and worker execution. `NEVAARIZE_CAPABILITY_MASK` sets the startup ceiling, `harness.setCapabilities` can only clear bits, and `orchestrator.setCapabilities(handle, mask)` assigns per-job child masks intersected with the parent mask. Worker and orchestrator children inherit the effective mask through `NEVAARIZE_CAPABILITY_MASK`, receive scrubbed environments with explicit overrides only, and apply `PR_SET_NO_NEW_PRIVS`, disabled dumpability, `umask 077`, zero core dumps, bounded CPU/memory/file-size/file-descriptor/process rlimits, closed extra descriptors, and process-group timeout kills.
7. Error boundaries: library `exit(1)` paths were removed in favor of structured diagnostics and catchable runtime exceptions; unhandled language exceptions and hardware traps return through the JIT recovery boundary instead of calling `exit`.

## Capability and Resource Surface

- Binary-safe file handles, filesystem mutation and metadata, argv forwarding, environment mutation, explicit process exit, and piped subprocess execution are provided by `system`.
- TCP, UDP, and Unix domain stream sockets are provided by `net`.
- Mutexes, semaphores, channels, cancellation tokens, and 64-bit atomics are provided by `sync`.
- HTTP requests support binary bodies, chunked transfer decoding, concurrent client handling through the thread pool, and configurable header and body limits.
- Hard-coded capacity caps are replaced by realtime cgroup/host-aware resource budgets documented in `docs/stdlib/README.md`, with explicit environment overrides and `NEVAARIZE_SMART_LIMITS=0` legacy fallback. A non-zero or derived memory budget produces catchable out-of-memory errors instead of silent corruption or process termination.
- CSV parsing handles RFC 4180 multiline quoted fields; tensor and AI operations validate negative dimensions, overflow, and shape compatibility; `math.Seed` provides a deterministic PRNG shared in semantics by JIT and evaluator.
- Release builds use the portable `x86-64-v2` baseline in `-std=c++26` mode with `-Os -mtune=generic`, stack protector, `_FORTIFY_SOURCE=2`, and static linkage of the allowlisted system C/C++ runtime only, with zero external libraries. Clang 18+ is the default compiler in the Docker sandbox; GCC 14+ also supports C++26 mode. A ThreadSanitizer build target is included.

## Verification Gates

Run inside the 50% free-capacity Docker sandbox:

- `./scripts/test.sh deps-check`: enforces the strict C++ stdlib-only dependency policy over source includes, manifests, vendored artifacts, Makefile flags, command-line overrides, guard self-tests, and binary dynamic linkage. See `docs/internals/dependency-policy.md`.
- `./scripts/test.sh adequacy`: deterministically scores 100/100 across semantics, differential oracle parity, resource policy, universality witnesses (Rule 110 and Brainfuck), HTTP hardening concurrency, strict dependency policy, and regression/portability checks.
- `./scripts/test.sh all`: golden, negative, and torture suites.
- `./scripts/test.sh harness`: protocol, jobs, sessions, capability matrix, transports, worker isolation, and invalid input tests.
- `./scripts/test.sh sandbox`: monotonic capability masks, startup masks, per-job mask subsets, environment scrubbing, explicit overrides, `no_new_privs`, rlimits, and evaluator/JIT/no-opt parity.
- `./scripts/test.sh stress-gc-suite`: golden and torture suites with collection forced every two allocations.
- `./scripts/test.sh asan-suite` and `./scripts/test.sh ubsan-suite`: sanitizer builds over golden and torture suites.
- `./scripts/test.sh valgrind tests/golden/08_http_server_and_json.nva`: leak and memory error check.
- `./scripts/test.sh diff 100 2026`: seeded differential JIT/no-opt/evaluator/IR pipeline comparisons.
- `./scripts/test.sh fuzz 3`: frontend, JIT, and JSON fuzz targets under ASan.
- `./scripts/test.sh build-tsan` and `./scripts/test.sh tsan tests/golden/07_async_concurrency.nva`: ThreadSanitizer build and async concurrency check. The runner falls back to bounded retries only when the TSan runtime reports shadow-mapping initialization failure under container ASLR restrictions; real race reports propagate immediately.
