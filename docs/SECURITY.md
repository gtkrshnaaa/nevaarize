# Nevaarize Security Model and Deployment Boundaries

Nevaarize is a native Linux x86-64-v2 programming language and service runtime implemented in pure C++26 with zero external runtime dependencies. This document is the canonical threat model and security boundary contract for the repository. It defines what the runtime and reference services protect, how each control is verified, and which guarantees are intentionally delegated to the operating system, an audited reverse proxy, or a sidecar adapter.

## 1. Scope and Assets

The supported runtime target is a static Linux x86-64-v2 binary linked only against the allowlisted system C/C++ runtime. The security model covers:

- Host credentials, tokens, and environment variables held by a service process.
- Availability and bounded resource consumption of services and child workers.
- Integrity and confidentiality of durable service state such as the `.nevaarize-jobs` store.
- Integrity of source validation, JIT execution, runtime bridges, and standard library primitives.
- Integrity of build inputs, dependency policy checks, and deterministic release artifacts.

Out of scope for this repository: non-x86-64 architectures, HTTP/3/QUIC, external SQL/cache/queue wire drivers, third-party service SDKs, host kernel compromise, and independent third-party security certification. Native TLS 1.3, HTTP/2, WebSocket, a durable WAL store, crash reports, and an opt-in Linux sandbox are first-party capabilities described below with their explicit residual boundaries.

## 2. Trust Boundaries and Controls

### 2.1 Runtime and Compiler Boundary

Source files and runtime inputs are untrusted data. Compiling and executing a `.nva` script is equivalent to running native code with the privileges of the process, so the runtime never treats script content as a privilege boundary by itself.

- Capability bits gate native operations: `1` filesystem read, `2` filesystem write, `4` network, and `8` environment. `NEVAARIZE_CAPABILITY_MASK` selects the startup ceiling, `harness.setCapabilities(mask)` is monotonic and can only clear bits, and `orchestrator.setCapabilities(handle, mask)` assigns child masks intersected with the parent ceiling.
- Lexer, parser, grammar validator, and evaluator enforce bounded parse depth, call depth, handles, memory, JSON size/depth, buffers, async queues, and HTTP limits. Denied operations fail closed with documented sentinel values or catchable runtime errors.
- Runtime bridges run under `JITExecutionGuard` so trap and exception paths cannot bypass C++ destructors or leak partial handle state. GC roots use precise frame and register root maps, and the executable soundness model checks 47 states, 182 transitions, and 318 invariants.
- Default in-process child execution does not create Linux namespaces, change UIDs, or assign cgroups. Set `NEVAARIZE_ORCHESTRATOR_SANDBOX=1` for external and worker children to require new user, mount, PID, network, UTS, IPC, and cgroup namespaces, a minimal read-only `pivot_root` rootfs with tmpfs scratch, seccomp-BPF syscall filtering, and optional delegated cgroup v2 limits via `NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT`. The sandbox fails closed when isolation cannot be established, uses `nevaarize-sandbox` as host name, denies sockets, ptrace, mount, fork, credential, and module syscalls with `EPERM`, and cleans staging directories and cgroups after timeout, cancellation, or close. Strong multi-tenant isolation still requires an outer unprivileged service UID and systemd or container deployment.

### 2.2 Network Edge and HTTP Boundary

The built-in runtime now includes native TLS 1.3 (X25519 key shares, AEAD records, X.509 validation, SNI, ALPN), bounded HTTP/2 frame helpers, and RFC 6455 WebSocket transport over existing HTTP patterns. HTTP/1.1 remains the default listener profile; HTTP/3/QUIC and external database/cache/queue wire protocols remain reverse-proxy or sidecar boundaries.

- Native TLS 1.3 uses bounded handshakes, records, certificate chains, and key-share counts, fails closed on malformed frames, and verifies certificates, hostnames, validity, key usage, basic constraints, and unknown critical extensions. Put an audited reverse proxy in front of public services when edge client-certificate policy, rate limiting, or mature TLS operations are required, and set `NEVAARIZE_HTTP_BIND_ADDR=127.0.0.1` for local reverse-proxy deployments.
- The server rejects malformed request lines, invalid header names or values, conflicting duplicate `Content-Length`, simultaneous `Content-Length` and `Transfer-Encoding`, and unsupported transfer encodings. Bounded defaults cover headers, bodies, read and write deadlines, connection count, and `503` overload rejection.
- The client supports bounded HTTP/1.1 keep-alive pooling and `https://` through native TLS 1.3, parses `Content-Length`, chunked, and bodyless responses incrementally, rejects conflicting framing headers and unexpected trailing bytes, and retries a stale pooled socket once only for idempotent methods. It does not follow redirects, decode compressed bodies automatically, or stream request bodies.
- Treat all request paths, headers, query parameters, bodies, and outbound URLs as untrusted input. Validate and allowlist outbound destinations before `http.Request` to prevent server-side request forgery. Keep the proxy and listener on a private interface.

### 2.3 Process, Worker, and Durable Job Boundary

The `orchestrator` module and the reference `/v1/jobs` service execute untrusted scripts in child processes instead of inside the API process. A crash, timeout, out-of-memory event, or hang becomes a failed or cancelled job rather than terminating the service.

- Child launches require the relevant capability bits, apply per-job child masks, scrub inherited environments down to `PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`, explicit orchestrator overrides, and the effective `NEVAARIZE_CAPABILITY_MASK`, and reject reserved mask overrides.
- By default `orchestrator.create` accepts only the current Nevaarize executable so job scripts remain inside runtime capability enforcement. Starting any other external binary requires `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1`. Set `NEVAARIZE_ORCHESTRATOR_SANDBOX=1` to require new user, mount, PID, network, UTS, IPC, and cgroup namespaces, a minimal read-only `pivot_root` rootfs with tmpfs scratch, and a seccomp-BPF syscall policy; optional delegated cgroup v2 limits are configured with `NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT`. The sandbox fails closed if namespace, rootfs, or seccomp setup fails. The durable job API and harness worker launch only the Nevaarize runtime.
- Child startup applies `PR_SET_NO_NEW_PRIVS`, disables dumpability, sets `umask 077`, zeroes core dumps, closes extra file descriptors, creates a process group, connects stdin to `/dev/null`, and applies bounded CPU, memory, file-size, file-descriptor, and process rlimits. Cancellation sends `SIGTERM` to the group and escalates to `SIGKILL` after the grace period.
- Without sandbox mode children still run with the parent UID and permissions. With `NEVAARIZE_ORCHESTRATOR_SANDBOX=1`, a private rootfs, read-only host `/usr` inputs, tmpfs `/tmp`, seccomp-BPF syscall denials (network, ptrace, mount, fork, credentials, modules, kernel interfaces), isolated namespaces, and optional delegated cgroup v2 limits apply. Production deployments should still use an outer unprivileged service UID and systemd or container isolation for defense in depth.
- The durable job store writes per-job files with mode `0600` through a temporary file, `fsync`, atomic rename, and parent directory `fsync`. Concurrent access is guarded by locks, queue and concurrency limits bound accepted work, and interrupted running jobs are classified at restart. The harness WAL store adds checksummed append-only records, fsync, atomic compaction with directory sync, torn-tail recovery, TTL cache entries, durable sessions, and visibility-timeout queues with explicit bounds.
- The reference service requires `NEVAARIZE_JOB_API_TOKEN`, compares bearer and `X-API-Key` credentials with `crypto.ConstantTimeEqual`, rejects missing or invalid credentials without echoing them, validates JSON request envelopes, enforces a maximum script size, rejects path traversal job IDs as not found, generates safe request IDs when supplied values exceed bounds, and keeps secrets out of stdout, stderr, metrics, and job records.

### 2.4 Secrets and Credential Boundary

Secrets must enter a service through runtime-injected environment variables or mounted files with restrictive permissions. They must never be committed, baked into container image layers, included in client bundles, or written to logs, metrics, error envelopes, or job records.

- Parent environments are not inherited by child workers by default. Pass required values explicitly with `orchestrator.setEnv` only for the job that needs them.
- Use `crypto.ConstantTimeEqual` for token, MAC, and tag comparisons. Use `crypto.RandomBytes` for identifiers, nonces, and salts, and bound `PBKDF2HMACSHA256` or `PBKDF2HMACSHA512` work plus request rate limits so attacker-controlled inputs cannot exhaust workers.
- HTTP responses and structured logs must not contain credentials, authorization headers, raw request bodies, or private keys. Rotate tokens through the deployment environment and restart the service when credentials change.
- Sidecar adapters that hold database or cache credentials remain outside the runtime process and must authenticate over a private network or protected Unix socket.

### 2.5 Build, Dependency, and Supply-Chain Boundary

The compiler, runtime, and standard library permit only the C++26 standard library, compiler-provided intrinsic headers, and the documented Linux/POSIX interface headers. External libraries, package managers, vendored code, and dynamic loading APIs are rejected.

- `scripts/check_dependencies.py` enforces source include and manifest policy before compilation and audits static binary linkage after linking against the documented allowlist. `tests/policy/` self-tests the guard against synthetic violations.
- Builds, tests, sanitizers, fuzzers, and benchmarks run inside the resource-capped Docker sandbox through `scripts/test.sh` using 50 percent of currently free CPU and RAM plus a swap limit equal to the memory limit.
- Release artifacts are produced locally by `scripts/package.sh` and `scripts/package_release.py` with deterministic timestamps, ownership, modes, sorted entries, manifest metadata, and checksum output. The repository does not use GitHub Actions or remote build services.
- The repository language hygiene gate rejects non-English prose markers, em dash punctuation, and emoji-like code points in tracked text to keep diagnostics and documentation reviewable.

### 2.6 Cryptography Boundary

The `crypto` module provides dependency-free secure random bytes, SHA-256, HMAC-SHA-256, PBKDF2-HMAC-SHA-256, SHA-512, HMAC-SHA-512, PBKDF2-HMAC-SHA-512, HKDF-SHA-256, RFC 8439 ChaCha20-Poly1305 authenticated encryption, strict hex, canonical base64, unpadded base64url, constant-time byte equality, X25519 key agreement, P-256 ECDSA, Ed25519, and bounded ASN.1/X.509 validation. Native TLS 1.3 uses these primitives with AEAD record protection, bounded handshakes, certificate verification, SNI, and ALPN.

- Never reuse a `(key, nonce)` pair with the same ChaCha20-Poly1305 key. Generate a fresh random 12-byte nonce per message or maintain a strictly monotonic per-key counter with durable uniqueness.
- Key material must stay in protected storage and is excluded from logs, metrics, diagnostics, crash reports, and release arguments. Release signing reads its seed from `NEVAARIZE_RELEASE_SEED_HEX`, signs archives with native Ed25519, and verifies signatures offline.
- Cryptographic code must not substitute integer equality for `ConstantTimeEqual` on secret values, must avoid logging secret material, and must validate decoded hex/base64 lengths before use. Malformed DER, unknown critical extensions, expired or mismatched certificates, and tampered signatures fail closed.

## 3. Explicit Non-Goals and Residual Risks

- **Explicit protocol boundaries:** HTTP/3 and QUIC, external database/cache/queue wire protocols, and third-party service SDKs remain outside the built-in runtime and require reverse-proxy or sidecar adapters. The embedded WAL store is not wire-compatible with external servers. Operators must validate sidecar authentication, network policy, and response handling.
- **Outer host isolation:** Capability masks, `no_new_privs`, rlimits, process groups, and the opt-in `NEVAARIZE_ORCHESTRATOR_SANDBOX` boundary harden children; multi-tenant deployments still require a dedicated unprivileged UID per trust domain plus outer systemd or container policy. Kernel compromise, privileged co-tenants, side channels, and formal verification remain outside scope.
- **Shared-process trust:** Do not execute mutually distrusting scripts inside the same process with a permissive capability mask. Use the durable job API, worker isolation, or a dedicated container per trust boundary.
- **Verification limits:** Sanitizers, differential oracles, fuzzing, failure injection, Valgrind, TSan, and the executable soundness model provide strong regression evidence but are not a formal proof or an independent third-party audit. Operators should review release changes and apply their own security review before sensitive deployments.
- **Host and side-channel exposure:** The model does not defend against a compromised kernel, privileged co-tenant, speculative execution attacks, or physical access to the host. Patch the host runtime, compiler toolchain, and reverse proxy through normal operating-system maintenance.

### 2.7 Observability and Crash Reports

- The harness trace ring records bounded W3C `traceparent` contexts with 256 spans maximum, 128-byte operation names, monotonic durations, and deterministic JSON rendering. HTTP clients propagate the current header and HTTP servers create child `http.request` spans; TLS, HTTP/2, WebSocket, orchestrator, job API, and WAL operations emit spans.
- Prometheus-compatible metrics render sorted `name value` lines with bounded names; metrics must not contain credentials, request bodies, or private key material.
- Crash reports are opt-in through `NEVAARIZE_CRASH_REPORT=1` and include mode, redacted diagnostics, active resource limits, and explicit opt-in verbose source excerpts. Tokens, passwords, API keys, and credential-like environment values are redacted before emission.

## 4. Deployment Checklist

- [ ] Run the static release binary as a dedicated unprivileged user with `umask 077`.
- [ ] Terminate TLS at an audited reverse proxy and keep the Nevaarize listener on `127.0.0.1` or a private network.
- [ ] Set explicit `NEVAARIZE_HTTP_*`, `NEVAARIZE_MAX_*`, worker rlimit, and job API queue, timeout, script, and output budgets.
- [ ] Set `NEVAARIZE_CAPABILITY_MASK` to the minimum required bits and run untrusted scripts through the job API or a worker with child mask `0`.
- [ ] Provide `NEVAARIZE_JOB_API_TOKEN` from a secret manager or protected environment, keep it out of logs and image layers, and rotate it on a schedule.
- [ ] Apply systemd hardening directives such as `NoNewPrivileges=true`, `ProtectSystem=strict`, `ProtectHome=true`, `PrivateTmp=true`, `PrivateDevices=true`, `MemoryMax=`, `TasksMax=`, and `CPUQuota=`, or equivalent container cgroup v2 and namespace isolation.
- [ ] Mount the durable job directory on a private filesystem with `ReadWritePaths` restricted to that directory and monitor disk usage.
- [ ] Put database, cache, queue, and outbound HTTPS adapters behind private sidecar services with their own credentials and network allowlists.
- [ ] Expose `/healthz` and `/readyz` only to the load balancer and keep `/metrics` authenticated and internal.
- [ ] Run `./scripts/test.sh verify` and `./scripts/test.sh product` after changes to runtime, HTTP, sandbox, or service code, and review release archives with `./scripts/test.sh packaging`.

## 5. Verification Mapping

The security controls in this document are exercised by repository gates:

- `tests/backend/run_backend_tests.py` (`32/32`): HTTP header, body, deadline, overload, parser rejection, keep-alive reuse, stale pooled connection recovery, strict response framing, bounded client behavior, graceful shutdown, logging, metrics, and crypto vector checks.
- `tests/backend/run_http_extensions_tests.py` (`16/16`): chunked streaming and incremental SSE, client-abort cleanup, Unix-domain HTTP listener, middleware, path parameters, cookies, multipart parsing, and retained HTTP/2, HTTP/3, WebSocket, database, cache, queue, and session boundaries.
- `tests/product/run_job_api_tests.py` (`35/35`): authenticated `/v1/jobs` lifecycle, invalid credential rejection without echo, request ID regeneration, script size enforcement, path traversal rejection, burst output integrity, capability-zero worker execution, persisted state recovery, graceful shutdown, and token-free logs.
- `tests/sandbox/run_sandbox_tests.py` (`9/9`), `tests/orchestrator/run_orchestrator_tests.py` (`17/17`), and `tests/diagnostics/run_diagnostics_tests.py` (`18/18`): monotonic capability masks, external executable opt-in boundary, per-job child masks, environment scrubbing, explicit overrides, `no_new_privs`, rlimits, descriptor closure, process supervision, blocking stdio integrity, peer job pumping, source-located bounded diagnostics, and timeout cancellation across JIT, no-opt JIT, and evaluator modes.
- `tests/stdlib/run_stdlib_expansion_tests.py` (`10/10`), `tests/stdlib/run_json_property_tests.py` (`2/2`), and `tests/golden/09_crypto_primitives.nva`: RFC vectors, tamper rejection, RFC 6901/7396 property oracles, ISO-8601 validation, atomic durable writes, and capability-denied writes.
- `tests/docs/run_language_hygiene.py` (`3/3`) and `tests/docs/run_docs_tests.py` (`68/68`): English-only policy, punctuation hygiene, canonical documentation loading, and security model presence checks.
- Full `./scripts/test.sh verify`: dependency policy, golden/negative/torture suites across release, stress-GC, ASan/LSan, and UBSan binaries, 10,000-case differential testing, failure injection, invariants, soundness model, resolver, adversarial matrix, Valgrind, TSan, fuzzing, adequacy `100/100`, stability `134/134`, and all `1266` examples.

See [the production backend guide](internals/backend-guide.md) for deployment examples, [the product harness guide](PRODUCT_HARNESS.md) for the durable job API contract, and [the runtime contract](internals/runtime-contract.md) for observable semantics.
