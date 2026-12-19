# Nevaarize Verification, Hardening, and Backend Readiness Status

This document is the current engineering status and roadmap for the Nevaarize Linux x86-64 runtime. It preserves the original non-negotiable architectural constraint: **pure native C++26 with zero external runtime or compiler dependencies**, executing directly to Linux x86-64 machine code and verified inside the isolated Docker sandbox (`scripts/test.sh`).

## 1. Current Contract and Baseline

The runtime is verified at the following baseline on Ubuntu 26.04.1 LTS:

- Golden, negative, and torture suites: 24 checks across release, stress-GC, ASan/LSan, and UBSan binaries (including `tests/golden/09_crypto_primitives.nva`).
- Terminal docs, language hygiene, installer, backlog, validator, orchestrator, sandbox, stdlib, JSON property, performance benchmark, packaging, LSP, and product gates: `tests/docs/run_docs_tests.py` (`68/68`), `tests/docs/run_language_hygiene.py` (`3/3`), `tests/installer/run_install_tests.py` (`31/31`), `tests/backlog/run_backlog_audit.py` (`5/5`, `245/245` targets), `tests/validator/run_validator_tests.py` (`42/42`), `tests/orchestrator/run_orchestrator_tests.py` (`17/17`), `tests/sandbox/run_sandbox_tests.py` (`8/8`), `tests/stdlib/run_stdlib_expansion_tests.py` (`10/10`), `tests/stdlib/run_json_property_tests.py` (`2/2`, 136 pointer cases and 75 merge cases across 3 modes), `tests/performance/run_benchmark_tests.py` (`2/2`), `tests/packaging/run_package_tests.py` (`9/9`), `tests/lsp/run_lsp_tests.py` (`11/11`), and `tests/product/run_job_api_tests.py` (`28/28`).
- Engine stability gate: `118/118` clustered checks in `tests/stability/run_stability.py` covering semantic parity, user-error isolation, resource/OOM boundaries, stress-GC, sanitizers, fail-closed hardening, allocation fault injection, full-grammar matrix, bounded soak, differential parity, and backend regression; see [Engine Stability Contract](./stability-contract.md).
- Adequacy: `100/100` across semantics/differential oracle, resource policy, universality witnesses, HTTP hardening, regression/portability, and backend hardening/operations (`32/32` backend checks).
- Differential testing: `10000/10000` seeded programs across optimized JIT, no-opt JIT, evaluator oracle, and IR optimizer checks without mismatch.
- Example corpus: `1266/1266` under release, stress-GC with GC invariant verification, ASan/LSan, and UBSan; Valgrind torture and backend-service example runs report zero errors and zero leaks.
- Adversarial boundary matrix, resolver tests, low-memory failure injection, mechanical GC/codegen/bridge/runtime-handle invariants, executable soundness model checker, TSan async/sync/HTTP/resolver gate, bounded memory soak, and seeded frontend/JIT/JSON fuzz targets are part of `./scripts/test.sh verify`.

The original prototype gaps recorded in earlier revisions of this document (conservative stack scanning, missing golden/negative/differential/fuzz harnesses, monolithic inline-only JIT, silent unsupported-node fallbacks, and unbounded HTTP defaults) are closed. Current code is organized by responsibility:

- `core/src/jit/`: `jit_compiler.cpp`, `jit_expr.cpp`, `jit_stmt.cpp`, `jit_runtime.cpp`, `jit_stdlib_bridge.cpp`, `jit_system_bridge.cpp`, `jit_crypto_bridge.cpp`, `jit_orchestrator_bridge.cpp`, and `jit_json_parser.cpp`.
- `core/src/docs*.cpp` and `core/include/docs.hpp`: embedded terminal documentation and topic/module dispatch.
- `core/stdlib/`: `http.cpp`, `http_client.cpp`, `resolver*.cpp`, `system.cpp`, `harness.cpp`, `crypto.cpp`, `orchestrator.cpp`, `orchestrator_io.cpp`, and AI/math/time/io/JSON/CSV/buffer/string/views/net/sync/claw modules. The `async` module methods dispatch through the JIT task runtime and evaluator helpers.
- `tests/`: golden/negative/torture, docs, validator, orchestrator, adequacy, differential, adversarial, backend, invariants, fuzz, harness, policy.

## 2. Completed Hardening Milestones

### Runtime and GC

- Precise JIT frame slot maps and in-image safepoint trampoline register snapshots replace conservative native stack scanning; arbitrary unregistered native stack words are never inspected.
- Runtime helpers defer collection through `JITExecutionGuard`; dead temporary slots are zeroed at statement boundaries; safepoint budget headroom forces collection before low-budget helper growth; helper OOM paths avoid leaking C++ stack strings.
- `--verify-jit` validates resolved frame-root metadata, safepoint trampoline encoding, call-site patch ranges, and executable-memory invariants before mapping executable code.
- Strict sequential IEEE-754 float accumulation is the default in optimized JIT, no-opt JIT, and the evaluator; accumulator reassociation requires `NEVAARIZE_FLOAT_REASSOC=1`.

### Networking, Backend HTTP, and Operations

- Built-in dependency-free resolver handles numeric IPv4/IPv6 literals, `localhost`, `/etc/hosts`, and bounded UDP DNS A/AAAA queries with validated responses and thread-local transaction IDs.
- HTTP server defaults are bounded: 64 KiB headers, 16 MiB bodies, 5 s request read deadline, 5 s response write deadline, and 1024 active connections with `503` overload rejection. All `NEVAARIZE_HTTP_*` limits are configurable and `0` disables the corresponding limit.
- HTTP request maps expose case-normalized `headers` and percent-decoded `query` maps; `http.Response(status, headers, body)` supports validated custom status/headers and text or JSON bodies; thrown handlers return escaped JSON `500`; `http.Stats(server)` exposes counters and configured limits.
- Request parsing rejects malformed request lines, invalid header tokens/values, conflicting duplicate `Content-Length`, simultaneous `Content-Length`/`Transfer-Encoding`, and unsupported transfer encodings.
- HTTP client is a separate bounded module (`http_client.cpp` plus thread-local `http_client_pool.cpp`) supporting `http.Request(method, url, headers, body, timeoutMs)`, bounded keep-alive connection reuse, incremental `Content-Length`/chunked/bodyless response framing, `NEVAARIZE_HTTP_MAX_RESPONSE_BYTES`, bounded timeouts, lowercase response headers, and explicit `https://` rejection. The strict response parser rejects conflicting `Transfer-Encoding`/`Content-Length`, duplicate `Content-Length`, unsupported transfer codings, malformed status lines or headers, oversized response headers, truncated bodies, and unexpected trailing bytes; stale pooled sockets are discarded and retried once only for idempotent methods. Pool bounds use `NEVAARIZE_HTTP_CLIENT_KEEPALIVE`, `NEVAARIZE_HTTP_CLIENT_MAX_IDLE`, `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS`, and `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS`. TLS termination stays at an audited reverse proxy as documented in `docs/internals/backend-guide.md`.
- `system.waitSignal(timeoutMs)` installs async-signal-safe `SIGINT`/`SIGTERM`/`SIGHUP` handlers for graceful `http.Stop` draining.
- `harness.logEvent` emits locked JSON logs on `stderr` with `NEVAARIZE_LOG_LEVEL` filtering; `harness.metric*` provides thread-safe integer metrics and deterministic Prometheus rendering.
- `crypto` provides dependency-free secure random bytes, SHA-256, HMAC-SHA-256, bounded PBKDF2-HMAC-SHA-256, constant-time byte equality, strict hex, and strict canonical base64.

### Verification and Supply Chain

- Strict dependency guard enforces C++ stdlib-only source, allowlisted Linux/POSIX headers, forbidden manifest/build-tool scanning, and static binary linkage policy before and after builds.
- Mechanical invariants cover GC roots/frames, codegen buffers, executable memory, allocating bridge guard coverage (`84` guarded entrypoints), longjmp error-path safety (`245` direct raise sites), fail-closed runtime handles (`105` invariants), and the bounded state-machine soundness model checker (`318` invariants across 47 states).
- Docker sandbox enforces 50% free CPU/RAM budgets and swap-thrash protection for every build, test, and benchmark invocation.
- Extended concurrency and soak gates are active: `tests/concurrency/run_tsan.py` covers async/sync/HTTP/resolver paths under ThreadSanitizer, and `tests/stability/run_soak.py` enforces bounded mixed-lifetime allocation churn under a hard GC budget and peak RSS cap.
- Syntax validator hardening covers every frontend layer: the lexer rejects invalid escapes, raw control characters, newline/trailing escape forms, and malformed numeric literals while sanitizing diagnostics; the parser enforces `return`, `throw`, and `import` terminators, function-scoped `return`, struct field separators, and duplicate parameter/field checks; the `-grammar` analyzer covers all built-ins, all `18` stdlib modules with case-insensitive method metadata, recursive relative local imports with imported-file diagnostics, and duplicate declarations. `tests/validator/run_validator_tests.py` runs `42/42` deterministic valid and invalid fixtures through both `-grammar` and runtime paths and is wired into `./scripts/test.sh validator` and full verification.
- Linux x86-64 orchestrator stdlib: `orchestrator` provides capability-gated supervised process jobs with per-job capability masks, process-group signaling, graceful cancellation and escalation, bound sync cancellation tokens, bounded stdout/stderr streaming capture, timeouts, scrubbed environment plus explicit overrides, working-directory configuration, and per-job plus runtime health maps. `tests/orchestrator/run_orchestrator_tests.py` passes `17/17` grammar, release, no-opt JIT, evaluator oracle, policy, capability, and `--verify-jit` checks and is wired into `./scripts/test.sh orchestrator` and full verification.
- Capability and process sandbox contract: `NEVAARIZE_CAPABILITY_MASK` sets the startup ceiling, `harness.setCapabilities(mask)` is monotonic and only clears bits, and `orchestrator.setCapabilities(handle, mask)` assigns per-job child masks intersected with the parent mask. `harness.runWorker`, `orchestrator`, and `system.runProcess` scrub inherited environments to a safe allowlist plus explicit overrides, reject reserved capability mask overrides, and apply `PR_SET_NO_NEW_PRIVS`, disabled dumpability, `umask 077`, zero core dumps, bounded CPU/memory/file-size/file-descriptor/process rlimits, closed extra descriptors, and process-group timeout kills. `tests/sandbox/run_sandbox_tests.py` passes `8/8` checks across JIT, no-opt JIT, and evaluator modes and is wired into `./scripts/test.sh sandbox`, `all`, and full verification. Outer systemd or container boundaries remain required for cgroups v2 and Linux namespace isolation.
- Terminal documentation: `nevaarize docs` and `nevaarize guide` provide topic navigation, aliases, search, full manual output, and per-module references for all 18 standard library modules with canonical Markdown lookup and embedded fallbacks. `tests/docs/run_docs_tests.py` passes `68/68` checks and is wired into `./scripts/test.sh docs`, `all`, and full verification. The root README, docs/spec, docs/stdlib, docs/mddocs, docs/internals, docs/index.html, and docs/pages were refreshed for current module counts, Linux x86-64 scope, CLI commands, and verification evidence.
- English-only language hygiene: `tests/docs/run_language_hygiene.py` scans all repository text files for non-English Indonesian prose markers, em dash characters, and emoji-like code points, and self-tests its detection rules against temporary fixture files. It passes `3/3` checks and is wired into `./scripts/test.sh hygiene`, `docs`, `all`, and full verification. Non-English comments in `core/stdlib/src/string.cpp` and `languagebench/bench_cpp.cpp` were rewritten in English, and em dash formatting was removed from source comments, diagnostics, example headers, and docs. The repository communication rule remains English-only across code, docs, comments, diagnostics, tests, and tasks.
- Curl installer and installation guide: `scripts/install.sh` downloads a GitHub source archive with `curl -fsSL` (or Python fallback), builds the release binary with the dependency guard while showing a clean minimalist progress bar with object-count build progress, hides compiler and make output on success, reports a bounded log tail on failure, verifies version and smoke execution, atomically installs the binary, cleans temporary directories, and prints PATH guidance. `docs/INSTALLATION.md` contains the complete installation tutorial, and `tests/installer/run_install_tests.py` passes `31/31` checks covering CLI and error paths, documentation surfaces, clean progress-bar output, concise failure diagnostics, a real archive extraction and release build, atomic install, cleanup, and smoke execution inside the Docker sandbox. It is wired into `./scripts/test.sh installer`, `all`, and full verification.
- Algorithm backlog reconciliation: all 245 cases tracked in `todo/planned-uncompleted-work/UNPROVISIONED_ALGORITHM_CASES.md` are implemented under `examples/richcodesample/` and marked complete, with `todo` READMEs reporting zero pending cases. `tests/backlog/run_backlog_audit.py` passes `5/5` checks and executes all `245/245` targets under the release binary with exit 0 and zero `[FAIL]` output; it is wired into `./scripts/test.sh backlog`, `all`, and full verification.
- Durable job API product harness: `harness` exposes `jobStoreInit`, `jobStoreSubmit`, `jobStoreGet`, `jobStoreList`, `jobStoreCancel`, and `jobStoreHealth` backed by atomic fsync+rename per-job persistence, bounded queue/concurrency/timeouts, idempotency replay, restart recovery, and sandboxed `orchestrator` worker processes with default capability mask 0. `services/jobApi/service.nva` exposes authenticated `/v1/jobs`, `/healthz`, `/readyz`, and `/metrics` endpoints with wildcard path routing and graceful shutdown. `tests/product/run_job_api_tests.py` passes `28/28` end-to-end checks and is wired into `./scripts/test.sh product`, `all`, and full verification; see `docs/PRODUCT_HARNESS.md`.
- Production stdlib expansion: `sync` adds read-write locks (`rwlockCreate`, `rwlockLockRead`, `rwlockLockWrite`, `rwlockUnlockRead`, `rwlockUnlockWrite`, `rwlockFree`, `rwlockIsLocked`) and wait groups (`waitGroupCreate`, `waitGroupAdd`, `waitGroupDone`, `waitGroupWait`, `waitGroupCount`, `waitGroupFree`); `crypto` adds RFC 8439 ChaCha20-Poly1305 AEAD (`ChaCha20Poly1305Encrypt`, `ChaCha20Poly1305Decrypt`) with constant-time tag verification and bounded payloads, plus SHA-512/HMAC-SHA-512/PBKDF2-HMAC-SHA-512, HKDF-SHA-256, and strict unpadded base64url (`Base64UrlEncode`, `Base64UrlDecode`); `json` adds RFC 6901 `PointerGet` with single-pass `~1`/`~0` decoding and byte-offset `LastError` reporting plus RFC 7396 `MergePatch` with non-mutating clones, null member removal, cycle detection, and `NEVAARIZE_JSON_MAX_DEPTH` enforcement; `time` adds strict RFC 3339 UTC `parseIso8601`/`formatIso8601` with fractional milliseconds, leap-year validation, and numeric timezone offsets; `io` adds `WriteFileAtomic` using the shared durable temp+fsync+rename+directory-fsync helper also used by the job store. `tests/stdlib/run_stdlib_expansion_tests.py` passes `10/10` checks across JIT, no-opt, and evaluator modes and is wired into `./scripts/test.sh stdlib`, `all`, and full verification. The deterministic JSON property suite `tests/stdlib/run_json_property_tests.py` passes `2/2` checks over 136 pointer cases and 75 merge-patch cases across all three modes using independent Python RFC 6901 and RFC 7396 oracles, validates input immutability, and is wired into the same commands; `tests/fuzz/fuzz_json.cpp` also exercises `PointerGet` and `MergePatch` on arbitrary parsed JSON inputs.

## 3. Current Verification Commands

```bash
./scripts/test.sh verify
./scripts/test.sh docs
./scripts/test.sh hygiene
./scripts/test.sh installer
./scripts/test.sh backlog
./scripts/test.sh validator
./scripts/test.sh orchestrator
./scripts/test.sh sandbox
./scripts/test.sh stdlib
./scripts/test.sh performance
./scripts/test.sh packaging
./scripts/test.sh lsp
./scripts/test.sh product
./scripts/test.sh stability
./scripts/test.sh adequacy
./scripts/test.sh backend
./scripts/test.sh invariants
./scripts/test.sh adversarial
./scripts/test.sh resolver
./scripts/test.sh failure-injection
./scripts/test.sh examples-stress
./scripts/test.sh examples-valgrind
```

The canonical deployment and security boundary is documented in `docs/internals/backend-guide.md`; standard library contracts live under `docs/stdlib/`.

- Default-mode benchmark recalibration: `languagebench/runComparison.sh` prints the active float mode and supports `BENCH_REPORT_FILE`. Same-run sandboxed reports are published at `languagebench/battle_report_strict.txt` (strict sequential IEEE-754 default: 25,130M Integer Add, 1,676M Double Arith, 2,374M String Concat, 689M Array Push, 103,168M Struct Access, 7.27 MB peak RAM) and `languagebench/battle_report.txt` (opt-in reassociation: 11,916M Double Arith). `tests/performance/run_benchmark_tests.py` passes `2/2` checks validating strict-default and opt-in benchmark runs and finite positive metrics for all five categories, wired into `./scripts/test.sh performance`, `all`, and full verification.
- Deterministic release packaging: `scripts/package.sh` and `scripts/package_release.py` produce reproducible `nevaarize-<version>-linux-x86_64.tar.gz` archives with `bin/nevaarize`, `README.md`, `LICENSE`, `docs/INSTALLATION.md`, canonical `docs/stdlib/*.md`, and `manifest.json`, plus `.sha256` checksum and external `.manifest.json` artifacts. Archives use fixed epoch mtimes, normalized ownership and modes, sorted entries, and timestamp-free gzip headers; outputs are atomically replaced. `Makefile` exposes `package`, `docs/RELEASE.md` documents the workflow, and `tests/packaging/run_package_tests.py` passes `9/9` checks for CLI/error handling, metadata, archive layout, extracted binary smoke/docs execution, determinism, version override, and wiring; it is wired into `./scripts/test.sh packaging`, `all`, and full verification.
- Language Server Protocol server: `nevaarize lsp` serves Content-Length framed JSON-RPC 2.0 over stdin/stdout with bounded message framing, full document sync, live `GrammarChecker` diagnostics with zero-based ranges and ANSI-free messages, markdown hover for keywords/builtins/stdlib modules/identifiers, global and alias-aware stdlib method completion, standard error responses, and clean `shutdown`/`exit` lifecycle handling. `tests/lsp/run_lsp_tests.py` passes `11/11` real framed-stdio checks, including decoded `file://` URI local import resolution and `didClose` document removal, and is wired into `./scripts/test.sh lsp`, `all`, and full verification; editor setup and protocol capabilities are documented in `docs/EDITORS.md`.

## 4. Remaining Roadmap (Non-Blocking Enhancements)

These items are explicitly optional extensions beyond the current 100/100 backend hardening gate:

1. **HTTP transport extensions**: connection reuse, keep-alive pool bounds, strict incremental response framing, and chunked decoding are implemented for the built-in client. Incremental application-level response streaming APIs and a Unix-socket deployment profile remain optional extensions. TLS remains outside the zero-dependency runtime boundary.
2. **External system adapters**: database, cache, queue, and third-party HTTPS integrations remain sidecar or in-tree protocol work; the runtime stays stateless and zero-dependency.

## 5. Acceptance Gates

Every change to compiler, runtime, or standard library must clear `./scripts/test.sh verify` in the resource-capped Linux x86-64 Docker sandbox, including dependency policy, golden/negative/torture across sanitizers, docs checks `68/68`, language hygiene checks `3/3`, installer checks `31/31`, backlog audit `5/5` (`245/245` targets), validator fixtures `42/42`, orchestrator checks `17/17`, sandbox checks `8/8`, stdlib expansion checks `10/10`, JSON property checks `2/2`, performance benchmark checks `2/2`, packaging checks `9/9`, LSP checks `11/11`, product API checks `28/28`, adequacy `100/100`, engine stability `118/118`, backend gate, differential, fuzzing, invariants and soundness model checker, resolver, failure injection, Valgrind, TSan async/sync/HTTP/resolver, bounded soak, and full example corpus gates. No syntax design changes, no external dependencies, and no host-root execution are permitted.
