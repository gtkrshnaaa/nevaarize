# Nevaarize Product Harness: Durable Job API

The product harness is a reference Nevaarize service that runs supervised user jobs on Linux x86-64 and exposes a durable authenticated HTTP API at `/v1/jobs`. It is built entirely from in-tree Nevaarize runtime and standard library primitives: `http` for the API edge, `json` for request and persistence envelopes, `crypto` for constant-time token verification and random identifiers, `harness` for the durable job store and metrics, and `orchestrator` for sandboxed child execution.

## Architecture

```text
client
  |
  | HTTPS (terminated by reverse proxy)
  v
reverse proxy (Caddy, nginx, Envoy)
  |
  | HTTP on 127.0.0.1 or private network
  v
products/services/jobApi/service.nva
  |-- auth, request IDs, validation, JSON error envelopes
  |-- harness.jobStore* durable state and background workers
  |      |-- jobs/<jobId>.job (atomic fsync + rename)
  |      |-- jobs/<jobId>/script.nva
  |      `-- bounded queue and concurrency control
  `-- orchestrator child processes
         |-- /proc/self/exe executing the job script
         |-- capability mask 0 by default
         |-- scrubbed environment
         |-- PR_SET_NO_NEW_PRIVS, umask 077, zero core dumps
         `-- CPU, memory, file-size, descriptor, process rlimits
```

The API process never executes untrusted scripts in-process. Every job runs in a separate child process supervised through `orchestrator`, so a crash, timeout, OOM, or hang becomes a failed or cancelled job instead of terminating the service. In production, run the service inside an outer systemd or container boundary with cgroups v2 and Linux namespaces as described in [backend-guide.md](internals/backend-guide.md).

## Quick Start

Build and start the service from the repository root:

```bash
./scripts/test.sh build

export NEVAARIZE_JOB_API_TOKEN="replace-with-a-long-random-token"
export NEVAARIZE_JOB_API_DIR="$PWD/.nevaarize-jobs"
export NEVAARIZE_HTTP_BIND_ADDR="127.0.0.1"
export NEVAARIZE_JOB_API_PORT="8080"

umask 077
./bin/nevaarize products/services/jobApi/service.nva
```

The service prints the bound port to `stdout` and emits structured JSON logs to `stderr`. Set `NEVAARIZE_JOB_API_PORT=0` to bind an ephemeral port for tests or local discovery.

Create a job with the bearer token:

```bash
curl -fsS -X POST "http://127.0.0.1:8080/v1/jobs" \
  -H "Authorization: Bearer $NEVAARIZE_JOB_API_TOKEN" \
  -H "Content-Type: application/json" \
  -H "Idempotency-Key: demo-001" \
  -d '{"script":"print(\"hello from nevaarize\")","timeoutMs":5000}'
```

Poll the job:

```bash
curl -fsS "http://127.0.0.1:8080/v1/jobs/<jobId>" \
  -H "Authorization: Bearer $NEVAARIZE_JOB_API_TOKEN"
```

## Authentication

Every `/v1/*` and `/metrics` request requires the configured token. Both header forms are accepted:

- `Authorization: Bearer <token>`
- `X-API-Key: <token>`

`/healthz` and `/readyz` are public for load balancer probes. Token comparison uses `crypto.ConstantTimeEqual`. The service refuses to start when `NEVAARIZE_JOB_API_TOKEN` is empty. Missing or invalid credentials return the stable `401` JSON envelope without echoing supplied values, and configured tokens are never written to stdout, stderr, metrics, or job records. Every response includes an `X-Request-Id` header; clients may supply a request ID up to 80 bytes, and longer or unsafe values are replaced with a generated 16-character hexadecimal ID.

## API Reference

Errors use one stable JSON envelope:

```json
{
  "error": {
    "code": "invalid_request",
    "message": "script must be a non-empty string"
  },
  "requestId": "a1b2c3d4e5f60708"
}
```

| Method | Path | Auth | Purpose |
|:---|:---|:---|:---|
| `GET` | `/healthz` | Public | Liveness probe, returns `{"status":"ok"}` |
| `GET` | `/readyz` | Public | Readiness probe, checks initialized durable store |
| `GET` | `/metrics` | Required | Prometheus text metrics from `harness.metricRender()` |
| `POST` | `/v1/jobs` | Required | Validate, persist, and enqueue a script; `202` new, `200` idempotent replay |
| `GET` | `/v1/jobs` | Required | List jobs newest first with `limit` and `offset` query parameters |
| `GET` | `/v1/jobs/<id>` | Required | Return job state, exit code, error, stdout, and stderr |
| `DELETE` | `/v1/jobs/<id>` | Required | Cancel a queued or running job; optional `graceMs` query parameter |

### `POST /v1/jobs`

Request body:

```json
{
  "script": "print(\"hello\")",
  "timeoutMs": 5000
}
```

`script` is required and must be a non-empty string within `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES`. `timeoutMs` is optional; `0` or omitted selects `NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS`. Send `Idempotency-Key` to replay an existing job for the same key with status `200` instead of creating a new job.

New jobs return `202 Accepted` with a `Location: /v1/jobs/<id>` header. Queue overflow returns `429` with error code `overloaded`. Invalid JSON or fields return `400` with `invalid_json` or `invalid_request`. Storage or initialization failures return `503`.

Job objects contain:

| Field | Meaning |
|:---|:---|
| `id` | Generated `job-<hex>` identifier |
| `state` | `queued`, `running`, `succeeded`, `failed`, `timed_out`, or `cancelled` |
| `createdAt`, `startedAt`, `finishedAt` | Unix epoch milliseconds, `0` when unset |
| `exitCode` | Child exit code, or `-1` while unavailable |
| `timeoutMs`, `maxOutputBytes` | Effective job limits |
| `timedOut`, `cancelled`, `cancelRequested` | State markers |
| `stdout`, `stderr` | Captured child streams on detail responses; omitted in list summaries |
| `error` | Stable error string such as `timeout`, `exit_code_2`, or `service_restarted` |

### `GET /v1/jobs`

Query parameters: `limit` (`1..200`, default `50`) and `offset` (default `0`). The response contains `jobs`, `count`, and `total`.

### `GET /v1/jobs/<id>`

Returns the full job record including `stdout` and `stderr`. Unknown IDs and IDs containing raw or encoded path separators return `404` with error code `not_found`; job IDs are resolved through the in-memory job map, not as filesystem paths.

### `DELETE /v1/jobs/<id>`

Marks a queued job `cancelled` immediately and returns `200`. A running job receives `cancelRequested: true` and returns `202`; the supervisor sends `SIGTERM` to the child process group and escalates to `SIGKILL` after the grace period. Poll `GET /v1/jobs/<id>` until the terminal state is `cancelled`.

## Durable Job Store

The native `harness` module exposes the durable store used by the service:

- `jobStoreInit(directory)` initializes the store directory and reloads existing job files. Interrupted `running` jobs become `failed` with error `service_restarted`; persisted `queued` jobs resume automatically. Requires filesystem read+write capability bits.
- `jobStoreSubmit(script, idempotencyKey, timeoutMs)` validates limits, persists the script and job record, enqueues the job, and starts a background worker when capacity is available.
- `jobStoreGet(id)` returns the durable job detail envelope.
- `jobStoreList(limit, offset)` returns a paginated summary list.
- `jobStoreCancel(id, graceMs)` cancels queued jobs immediately or marks running jobs for process-group termination.
- `jobStoreHealth()` returns configured concurrency, queue, timeout, output, script, and capability-mask limits.

Each job persists atomically under `<store>/jobs/`:

```text
jobs/
  <jobId>.job          metadata and bounded stdout/stderr (base64 fields)
  <jobId>/script.nva   immutable script text for the job
```

Writes use a temporary file, `fsync`, atomic `rename`, and parent directory `fsync`. Job files are mode `0600`; run the service with `umask 077` so directories are private to the service user.

## Configuration

| Variable | Default | Purpose |
|:---|:---|:---|
| `NEVAARIZE_JOB_API_TOKEN` | required | Bearer/X-API-Key shared token |
| `NEVAARIZE_JOB_API_DIR` | `.nevaarize-jobs` | Durable store root directory |
| `NEVAARIZE_JOB_API_PORT` | `8080` | HTTP listen port (`0` for ephemeral) |
| `NEVAARIZE_JOB_API_MAX_CONCURRENT` | derived from CPU (`1..64`) | Concurrent running job workers |
| `NEVAARIZE_JOB_API_MAX_QUEUE` | derived from async capacity (`0` unlimited) | Maximum queued jobs |
| `NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS` | `30000` | Default job timeout |
| `NEVAARIZE_JOB_API_MAX_TIMEOUT_MS` | `300000` | Maximum accepted timeout |
| `NEVAARIZE_JOB_API_MAX_OUTPUT_BYTES` | `1048576` | Per-stream captured output ceiling |
| `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES` | `262144` | Maximum script size |
| `NEVAARIZE_JOB_API_CANCEL_GRACE_MS` | `1000` | Default graceful cancellation grace |
| `NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK` | `0` | Child capability mask intersected with parent mask |
| `NEVAARIZE_WORKER_MEMORY_BYTES` | derived `64 MiB..4 GiB` | Child `RLIMIT_AS` memory ceiling |
| `NEVAARIZE_WORKER_NOFILE` | `256` | Child file-descriptor limit |
| `NEVAARIZE_WORKER_FSIZE_BYTES` | `67108864` | Child file-size limit |
| `NEVAARIZE_WORKER_MAX_PROCESSES` | `256` | Child process limit |
| `NEVAARIZE_HTTP_BIND_ADDR` | `0.0.0.0` | Bind address; use `127.0.0.1` behind a local proxy |

Child processes inherit only the safe environment allowlist (`PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`), the effective `NEVAARIZE_CAPABILITY_MASK`, and no parent secrets. The service itself needs filesystem read/write, network, and environment access, while user scripts run with mask `0` by default and therefore cannot read files, write files, open network sockets, or read environment variables.

## Production Deployment Boundary

Keep the Nevaarize listener on loopback or a private network behind a TLS-terminating reverse proxy. Run the process as a dedicated unprivileged user inside systemd or a container with cgroups v2 and namespace isolation. The canonical trust model, residual risks, deployment checklist, and verification mapping are in [docs/SECURITY.md](SECURITY.md). Example systemd hardening directives:

```ini
[Service]
User=nevaarize
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
PrivateDevices=true
RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX
MemoryMax=1G
TasksMax=512
CPUQuota=200%
ReadWritePaths=/var/lib/nevaarize/jobs
```

The service is currently a single-node durable reference harness: the local store survives process restarts on the same filesystem. Horizontal scaling requires routing jobs to a single owner node or moving the job store and queue behind a shared sidecar service.

## Verification

Run the full end-to-end product suite inside the resource-capped Docker sandbox:

```bash
./scripts/test.sh product
```

`tests/product/run_job_api_tests.py` checks `35` behaviors: service startup, public health/readiness, auth and request IDs, invalid credential rejection without echo, request ID regeneration, validation errors, script size enforcement, encoded path traversal rejection, durable recovery of interrupted and queued jobs, `202` job creation and `Location`, bounded queue overload `429`, queued and running cancellation, idempotency replay, capability-zero worker execution, burst output integrity across pipe capacity, job detail/list pagination, Prometheus metrics, graceful SIGTERM shutdown, token-free logs, and persistence across service restart.
