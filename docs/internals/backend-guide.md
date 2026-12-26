# Nevaarize Production Backend Guide

This guide defines the deployment contract for using Nevaarize as a resilient Linux x86-64 backend service with zero external runtime dependencies. The runtime remains intentionally bounded: the supported target is Linux x86-64 with a static native binary, and TLS termination is provided by an audited reverse proxy at the network edge. The canonical threat model, residual risks, deployment checklist, and verification mapping are in [docs/SECURITY.md](../SECURITY.md).

## 1. Service Boundary and TLS

The runtime includes bounded native TLS 1.3, HTTP/2 frame helpers, and RFC 6455 WebSocket transport, while HTTP/3/QUIC and external SQL/cache/queue wire protocols remain outside the built-in runtime. For public deployments an audited reverse proxy such as Envoy, nginx, or Caddy is still recommended at the edge:

- Use native TLS 1.3 for in-tree service-to-service or controlled HTTPS deployments, or terminate public TLS and client certificates at the proxy.
- Enforce edge request line, header, body, and idle timeouts at the proxy when deployed.
- Forward HTTP or HTTPS to Nevaarize over a private network or Unix-domain-backed adapter.
- Keep the Nevaarize listener on `127.0.0.1` when the proxy shares a network namespace; set `NEVAARIZE_HTTP_BIND_ADDR` explicitly rather than relying on `0.0.0.0` in production.
- Use `https://` with `http.TlsConnect` or the bounded client transport for outbound HTTPS APIs; validate destinations and keep credentials out of logs.

Nevaarize is responsible for application-level request validation, bounded request processing, structured errors, graceful draining, logs, metrics, and capability isolation.

## 2. Operational Limits

Capacity defaults are derived in realtime from the container cgroup limit or host headroom with safety reserve, floor, and ceiling. Explicit env values override derived defaults exactly, `0` keeps its documented unlimited or disabled meaning, and `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults. The snapshot refreshes every 500 ms by default, tightens quickly under pressure or PSI, restores capacity smoothly when headroom returns, retains the last valid limits on probe failure, and reports stale state in `http.Stats`. 503 on real saturation is expected admission control, not an engine fault.

| Variable | Default | Production guidance |
|:---|:---|:---|
| `NEVAARIZE_HTTP_BIND_ADDR` | `0.0.0.0` | Prefer `127.0.0.1` behind a local proxy |
| `NEVAARIZE_HTTP_MAX_HEADER_BYTES` | `65536` | Keep small; proxy should enforce the same cap; applies to client response headers |
| `NEVAARIZE_HTTP_MAX_BODY_BYTES` | Derived `1 MiB..16 MiB` | Explicit env exact; lower for JSON APIs; return `413` early |
| `NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET` | Derived `1 MiB..512 MiB` | Aggregate concurrent body bytes; excess gets `503` |
| `NEVAARIZE_HTTP_READ_TIMEOUT_MS` | `5000` | Total slow-client budget; lower for internal APIs |
| `NEVAARIZE_HTTP_WRITE_TIMEOUT_MS` | `5000` | Bound slow clients and backpressure |
| `NEVAARIZE_HTTP_MAX_CONNECTIONS` | Derived `64..16384` | Memory and CPU derived; `0` unlimited; excess gets `503` |
| `NEVAARIZE_HTTP_WORKERS` | Derived `2..32` when unset or `0` | CPU and stack reserve derived; positive env overrides exactly |
| `NEVAARIZE_HTTP_CLIENT_KEEPALIVE` | `1` | Keep enabled for bounded client reuse; `0` forces close per request |
| `NEVAARIZE_HTTP_CLIENT_MAX_IDLE` | `4` | Idle sockets per thread; capped `64`; `0` disables pooling |
| `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS` | `30000` | Idle pooled socket expiry; capped `300000`; `0` disables expiry |
| `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` | `1000` | Requests per pooled client connection before close; `0` unlimited |
| `NEVAARIZE_MAX_MEMORY_BYTES` | Derived from realtime headroom | Cgroup or host aware; explicit value exact; `0` unlimited |
| `NEVAARIZE_MAX_ASYNC_QUEUE` | Derived `64..4096` | Finite smart default; explicit `0` unlimited |
| `NEVAARIZE_MAX_HANDLES` | Derived `1024..65536` | Cap files, sockets, buffers, and views; explicit `0` unlimited |
| `NEVAARIZE_LOG_LEVEL` | `info` | Keep `debug` off in production |
| `NEVAARIZE_CAPABILITY_MASK` | `15` | Startup ceiling; runtime mask can only clear bits |
| `NEVAARIZE_WORKER_MEMORY_BYTES` | Derived `64 MiB..4 GiB` | Child `RLIMIT_AS` ceiling; explicit `0` disables |
| `NEVAARIZE_SMART_LIMITS` | `1` | Enable derived defaults; `0` restores legacy static defaults |
| `NEVAARIZE_RESOURCE_REFRESH_MS` | `500` | Probe interval in ms (`10..60000`) |
| `NEVAARIZE_RESOURCE_LOG` | Disabled | Set `1` to emit effective budget summary on stderr at startup |
| `NEVAARIZE_WORKER_NOFILE` | `256` | Child file-descriptor limit |
| `NEVAARIZE_WORKER_FSIZE_BYTES` | `67108864` | Child file-size limit |
| `NEVAARIZE_WORKER_MAX_PROCESSES` | `256` | Child process limit |

`http.Server` rejects malformed request lines, invalid headers, conflicting `Content-Length` and `Transfer-Encoding`, duplicate conflicting lengths, and unsupported transfer encodings. Exceeding limits produces fixed `400`, `408`, `413`, `431`, or `503` responses instead of unbounded allocation.

## 3. HTTP Runtime Architecture and Tuning

The built-in HTTP/1.1 server is designed for bounded memory and predictable latency while keeping syscall and allocation overhead low:

- Dedicated keep-alive workers are derived from the realtime CPU budget and memory stack reserve (`2..32` workers, with a stable pool that is not churned per request). Set `NEVAARIZE_HTTP_WORKERS` to override the automatic default; `0` or unset selects automatic derivation.
- Worker queues hand off completed keep-alive connections under a single short spin lock so active workers stay busy without spawning work per request.
- Idle keep-alive descriptors are tracked in a Linux epoll set keyed directly by descriptor, avoiding O(n) poll-array rebuilds and O(n^2) readiness matching at high connection counts. The accept loop disarms each ready descriptor before enqueueing it to a worker.
- Static routes prebuild keep-alive and close wire responses at registration time. Dynamic routes parse headers incrementally, store common bodies inline, and build responses into a reusable thread-local raw buffer.
- Request headers are validated with ASCII lookup tables and case-folded comparisons; unknown header names still pass full HTTP token validation.
- Worker request state, route cache entries, and HTTP scratch buffers are reused across keep-alive requests. Per-thread GC state is initialized lazily and the process uses a single allocator arena to avoid per-worker malloc arena growth.
- Async task, synchronization, buffer, view, and file handle registries use 64-stripe mutexes with atomic slot accounting so independent handles do not serialize behind one global lock.
- Tensor and AI matrix multiplication select runtime-dispatched AVX2 row kernels when the CPU reports AVX2 and fall back to scalar loops on baseline hardware without changing arithmetic order.
- The outbound client keeps a bounded thread-local idle pool keyed by host and port, parses exact response framing incrementally, rejects conflicting framing headers, malformed status lines or headers, oversized response headers, truncated bodies, and trailing bytes, and retries stale pooled connections once only for idempotent methods. Idle descriptors are closed on pool eviction, timeout, and thread exit.
- Release artifacts are built statically with `-flto`: cold code uses `-Oz`, hot runtime/stdlib units use `-Os`, and hot objects are linked together. This keeps code pages and unwind metadata compact without sacrificing HTTP or JSON hot-path throughput.

## 4. Graceful Lifecycle

Install signal handling and start the listener in a predictable order:

```nva
import stdlib http as http
import stdlib harness as h
import stdlib system as sys

function handleHealth(req) {
    return http.Response(200, {"Content-Type": "text/plain"}, "ok")
}

srv = http.Server(8080)
http.Route(srv, "GET", "/health", handleHealth)
http.ListenAsync(srv)
h.logEvent("info", "service-ready", {"port": 8080})
sig = sys.waitSignal(30000)
h.logEvent("info", "shutdown-requested", {"signal": sig})
http.Stop(srv)
```

- `system.waitSignal(timeoutMs)` installs async-signal-safe handlers for `SIGINT`, `SIGTERM`, and `SIGHUP`.
- `http.Stop` stops accepting new connections and waits for active client handlers to finish. With read and write deadlines configured, slow clients cannot hold workers indefinitely.
- Return non-zero only for startup failures. A normal signal-driven exit should return `0`.
- Keep handlers bounded. Offload untrusted or potentially crashing work with `harness.runWorker` so child failure or timeout cannot terminate the service process.
- Use the `orchestrator` module for supervised long-running child process groups instead of ad hoc spawn loops. It enforces capability checks, per-job capability masks, scrubbed environment variables, bounded stdout/stderr capture, process-group SIGTERM/SIGKILL escalation, optional sync cancellation tokens, and status/health maps. Child processes still run with the service UID and no namespace or cgroup ownership, so apply OS users and outer systemd or container boundaries for stronger isolation.

## 5. Health, Logs, and Metrics

Expose `/healthz` for liveness and `/readyz` for readiness on an internal port or restricted namespace. The server records protocol, overload, handler-error, byte counters, and effective dynamic limits through `http.Stats(server)`. Set `NEVAARIZE_RESOURCE_LOG=1` to emit the startup budget summary with budget source, headroom, and derived limits on stderr.

Use `harness.logEvent(level, message, fields)` for structured JSON logs on `stderr`. Reserve machine-readable protocol output for the harness transport on `stdout`; never write logs there.

Track service counters with `harness.metricAdd` and `harness.metricSet`, and expose deterministic Prometheus text through an internal `/metrics` route:

```nva
function handleMetrics(req) {
    return http.Response(200, {
        "Content-Type": "text/plain; version=0.0.4"
    }, harness.metricRender())
}
```

Do not include secrets, credentials, tokens, or raw request bodies in logs or metrics. Add request IDs at the proxy and echo a validated request ID in responses for correlation.

## 6. Security and Isolation

- The runtime process sandbox contract is monotonic and fail-closed. `NEVAARIZE_CAPABILITY_MASK` selects the startup capability ceiling; `harness.setCapabilities(mask)` can only clear bits and cannot re-enable dropped capabilities. `orchestrator.setCapabilities(handle, mask)` assigns each job a mask intersected with the parent mask.
- `harness.runWorker`, `orchestrator`, and `system.runProcess` scrub inherited parent environments down to `PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`, explicit orchestrator overrides, and the effective capability mask. Secrets must be passed intentionally through `orchestrator.setEnv`, never inherited by default. `NEVAARIZE_CAPABILITY_MASK` is reserved and rejected by `setEnv`.
- Child startup applies `PR_SET_NO_NEW_PRIVS`, disables dumpability, sets `umask 077`, zeroes core dumps, closes extra file descriptors, launches in its own process group, and enforces bounded CPU, memory, file-size, file-descriptor, and process rlimits. A timeout or cancellation kills the entire process group.
- Run the static binary as an unprivileged non-root user in a container with a read-only filesystem and resource limits.
- Restrict `harness.setCapabilities(mask)` at startup to the exact bits needed (`1` read, `2` write, `4` network, `8` environment). Drop the environment capability after reading configuration if possible. Remember that reducing the mask is permanent for the process lifetime.
- Set `NEVAARIZE_ORCHESTRATOR_SANDBOX=1` to run orchestrated and worker children in new Linux user, mount, PID, network, UTS, IPC, and cgroup namespaces with a minimal read-only `pivot_root` rootfs, tmpfs scratch, seccomp-BPF syscall policy, and delegated cgroup v2 limits through `NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT`. The sandbox fails closed if namespace, rootfs, seccomp, or configured cgroup setup cannot be established. Keep an outer systemd or container boundary (`NoNewPrivileges=true`, `ProtectSystem=strict`, `ProtectHome=true`, `PrivateTmp=true`, `PrivateDevices=true`, `MemoryMax=`, `TasksMax=`, `CPUQuota=`) for defense in depth and dedicated unprivileged service users for multi-tenant isolation.
- Treat all request headers, paths, query strings, bodies, and outbound URLs as untrusted input. Validate and allowlist outbound destinations before `http.Request` to prevent SSRF.
- The standard library includes native TLS 1.3, X.509 validation, X25519, P-256, Ed25519, and bounded HTTP/2 and WebSocket transport, but has no SQL database driver or high-level authentication framework. Use `crypto` (`SHA256`, `HMACSHA256`, `PBKDF2HMACSHA256`, `RandomBytes`, `ConstantTimeEqual`, hex/base64) for token and password primitives, bound PBKDF2 work and rate-limit verification paths, and put external database or third-party protocol access behind a private sidecar adapter. Keep secret material in runtime-injected environment variables or mounted files, never in image layers or repository files.
- Keep the process stateless for horizontal scaling; store durable state in an external system behind the sidecar boundary.

## 7. Verification Contract

A backend change is deployable only after `./scripts/test.sh verify` passes on Ubuntu 26.04 LTS in the resource-capped Docker sandbox. This includes `tests/resources/run_resource_budget_tests.py` (`22/22` dynamic resource budget checks), `tests/backend/run_backend_tests.py` (`32/32` checks) covering headers, query decoding, response envelopes, parser rejection, limits, slow-client deadlines, overload `503`, graceful signal shutdown, structured logs, metrics, HTTP stats, chunked client/server paths, client connection reuse, keep-alive disable, stale pooled connection recovery, strict client response framing, response header limits, bounded client timeouts, response size limits, and crypto RFC vectors/random/error paths, `tests/sandbox/run_sandbox_tests.py` (`9/9` checks across JIT, no-opt JIT, and evaluator modes for monotonic masks, external executable opt-in boundary, per-job masks, environment scrubbing, `no_new_privs`, and rlimits), `tests/product/run_job_api_tests.py` (`35/35` end-to-end checks for the durable `/v1/jobs` reference harness including invalid credential rejection without echo, request ID regeneration, script size enforcement, encoded path traversal rejection, burst output integrity, and token-free logs), `tests/backend/run_http_extensions_tests.py` (`16/16` checks for chunked streaming, incremental SSE, client-abort cleanup, Unix-domain listeners, middleware, path parameters, cookies, multipart parsing, and retained protocol/sidecar boundaries), and the full sanitizer, differential, fuzz, Valgrind, resolver, and stress-GC gates. The durable job API architecture, endpoints, configuration, and deployment contract are documented in `docs/PRODUCT_HARNESS.md`; the canonical trust model and security boundaries are in `docs/SECURITY.md`.
