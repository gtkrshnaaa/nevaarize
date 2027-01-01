# Standard Library: `harness`

The `harness` module provides the transport primitives for a headless bidirectional JSON backend. `stdout` is reserved for protocol frames, while diagnostics are written to `stderr`. All line writes are serialized by a native mutex so concurrent handlers cannot interleave partial frames.

```nva
import stdlib harness as h
```

## Function Reference

- `readLine()` / `ReadLine()`: Reads one LF-terminated line from `stdin` using a buffered file descriptor reader, strips trailing LF and optional CR, and returns the line as a string. Returns an empty string at end of file.
- `eof()` / `Eof()`: Returns `1` after `readLine` observed end of input, otherwise `0`.
- `lastLineTruncated()` / `LastLineTruncated()`: Returns `1` if the last line exceeded the configured frame limit. Oversized input is drained through the next newline or EOF instead of allocating unbounded memory.
- `writeLine(text)` / `WriteLine(text)`: Writes `text` followed by LF to `stdout` as one locked frame write. Returns bytes written or `-1`.
- `write(text)` / `Write(text)`: Writes raw bytes to `stdout` without a newline. Returns bytes written or `-1`.
- `flush()` / `Flush()`: Flushes streams. Transports use direct file descriptor writes, so frames are already visible immediately.
- `log(text)` / `Log(text)`: Writes a locked diagnostic line to `stderr`. Returns bytes written or `-1`.
- `logEvent(level, message, fields)` / `LogEvent(...)`: Writes one locked structured JSON line to `stderr` with `ts`, `level`, `message`, and `fields` keys. Levels are `debug`, `info`, `warn`, `error`; `NEVAARIZE_LOG_LEVEL` filters lower levels (default `info`). Returns bytes written, `0` when filtered, or `-1` for invalid input.
- `metricAdd(name, delta)` / `metricSet(name, value)` / `metricGet(name)`: Thread-safe integer metric update and lookup. Names must match Prometheus-style `[A-Za-z_:][A-Za-z0-9_:]*` and are limited to 200 bytes. Invalid names return `-1`; `metricGet` returns `0` for an unset valid name.
- `metricRender()`: Returns deterministic sorted Prometheus text lines (`name value\n`).
- `metricReset()`: Clears all metrics and returns the number of cleared names.
- `bytesRead()` / `BytesRead()`: Total transport bytes read since start or last reset.
- `bytesWritten()` / `BytesWritten()`: Total protocol bytes written since start or last reset.
- `linesRead()` / `LinesRead()`: Number of complete lines read.
- `resetMetrics()` / `ResetMetrics()`: Resets transport counters.

## Transport Control

- `listenUnix(path)` / `ListenUnix(path)`: Creates an `AF_UNIX` stream listener bound to `path` and removes stale socket file first. Returns `1` or `-1`.
- `acceptUnix()` / `AcceptUnix()`: Accepts one client, switches `readLine` and `writeLine` to that socket, and resets buffered reader state.
- `closeUnix()` / `CloseUnix()`: Closes client and listener, removes socket path, and restores standard input/output descriptors.
- `env(name)` / `Env(name)`: Reads environment variable when environment capability is enabled, otherwise returns empty string.

## Capabilities Sandbox

- `setCapabilities(mask)` / `SetCapabilities(mask)`: Monotonically clears capability bits and returns the effective mask. Passing `15` after dropping to `0` returns `0`; dropped bits cannot be re-enabled.
- `capabilities()` / `Capabilities()`: Returns current mask. Default is `15` or the validated startup value from `NEVAARIZE_CAPABILITY_MASK`.
- Bits: `1` filesystem read, `2` filesystem write, `4` network, `8` environment.
- The capability gate is enforced at every native runtime boundary: `io`, `json.ParseJSON`, `csv.ParseCSV`, `claw.CrawlFile`, `ai.loadModel`, `ai.saveModel`, `system`, `net`, HTTP servers and clients, `harness.listenUnix`, `harness.env`, `harness.runWorker`, `buffer`, stream, and view handles.
- `harness.runWorker` requires the filesystem read bit and passes the current mask to the child through `NEVAARIZE_CAPABILITY_MASK`; child masks are monotonic and cannot be raised by script code.
- Capability denial returns the documented empty, zero, `-1`, or map `exitCode: -1` result, or raises a catchable runtime error for HTTP server creation and routing.

## Sessions, Jobs, and Backpressure

- `sessionOpen(id)` / `sessionClose(id)` / `sessionExists(id)` / `sessionCount()`: Thread-safe session registry.
- `jobOpen(id)`: Registers a job if active count is below `setMaxJobs`; returns `0` for duplicate id or overload.
- `jobClose(id)` / `jobCancel(id)` / `jobIsCancelled(id)` / `jobActiveCount()`: Thread-safe job lifecycle and cooperative cancellation flags.
- `setMaxJobs(maxJobs)`: Sets the concurrent active job cap. `0` means unlimited; the value is returned for confirmation.
- Reference harness uses these primitives with async worker tasks, yielding overload errors before queue growth and cooperative cancelling running jobs.

## Worker Isolation

- `runWorker(scriptPath, inputText, timeoutMs)` / `RunWorker(...)`: Executes a script in a separate child process using `/proc/self/exe`, redirected stdin/stdout/stderr temp files, scrubbed environment, inherited monotonic capability mask, `PR_SET_NO_NEW_PRIVS`, disabled dumpability, `umask 077`, closed extra descriptors, resource limits, process-group timeout kill, and parent deadline enforcement. Returns a map with `exitCode`, `timedOut`, `stdout`, and `stderr`.
- Worker crash or timeout never terminates the parent harness.
- Worker environment inherits only safe allowlist variables (`PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`) plus `NEVAARIZE_CAPABILITY_MASK`; parent secrets and arbitrary variables are scrubbed.
- Worker resource limits: `NEVAARIZE_WORKER_MEMORY_BYTES` (`RLIMIT_AS`, smart default derived `64 MiB..4 GiB` from realtime memory headroom, explicit `0` disables), `NEVAARIZE_WORKER_NOFILE` (`RLIMIT_NOFILE`, default `256`), `NEVAARIZE_WORKER_FSIZE_BYTES` (`RLIMIT_FSIZE`, default `67108864` bytes), and `NEVAARIZE_WORKER_MAX_PROCESSES` (`RLIMIT_NPROC`, default `256`). CPU time is bounded from `timeoutMs`.

## Durable Job Store

The harness module also provides a durable job store used by the reference `/v1/jobs` product service (`products/services/jobApi/service.nva`). Methods return deterministic JSON envelopes, require filesystem read+write capability bits, and run jobs in background child processes through `orchestrator`:

- `jobStoreInit(directory)` initializes the store, loads existing job files, marks interrupted `running` jobs as `failed` with error `service_restarted`, and resumes persisted `queued` jobs.
- `jobStoreSubmit(script, idempotencyKey, timeoutMs)` validates script and queue limits, persists `jobs/<id>.job` and `jobs/<id>/script.nva` with atomic `fsync`+rename writes, and enqueues the job. With a non-empty idempotency key it replays the existing job with `duplicate: 1`.
- `jobStoreGet(id)` returns the full job record including `stdout` and `stderr`.
- `jobStoreList(limit, offset)` returns newest-first job summaries with `jobs`, `count`, and `total`.
- `jobStoreCancel(id, graceMs)` cancels queued jobs immediately and marks running jobs for process-group `SIGTERM` then `SIGKILL` escalation.
- `jobStoreHealth()` returns initialization state, queue/running counts, and configured limits.

Job fields: `id`, `state` (`queued`, `running`, `succeeded`, `failed`, `timed_out`, `cancelled`), `createdAt`, `startedAt`, `finishedAt`, `exitCode`, `timeoutMs`, `maxOutputBytes`, `timedOut`, `cancelled`, `cancelRequested`, `stdout`, `stderr`, and `error`. Disk format stores metadata plus base64 text fields in mode `0600` files; scripts are immutable per job.

Configuration:

- `NEVAARIZE_JOB_API_MAX_CONCURRENT` default `4`, concurrent running job workers (`1..64`).
- `NEVAARIZE_JOB_API_MAX_QUEUE` default `64`, maximum queued jobs (`0` unlimited).
- `NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS` default `30000`, default job timeout.
- `NEVAARIZE_JOB_API_MAX_TIMEOUT_MS` default `300000`, maximum accepted timeout.
- `NEVAARIZE_JOB_API_MAX_OUTPUT_BYTES` default `1048576`, per-stream captured output ceiling.
- `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES` default `262144`, maximum script size.
- `NEVAARIZE_JOB_API_CANCEL_GRACE_MS` default `1000`, default graceful cancellation grace.
- `NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK` default `0`, child capability mask intersected with parent mask.

## Limits

- `NEVAARIZE_HARNESS_MAX_LINE_BYTES` sets the maximum accepted line length. Default is `0` (unlimited). When non-zero, oversized lines are drained without allocating beyond the limit.
- `NEVAARIZE_HARNESS_MAX_JOBS` sets the initial concurrent job cap. Default is `0` (unlimited).
- `NEVAARIZE_MAX_HANDLES` caps live session ids. Default is `0` (unlimited).
- Worker timeout is caller supplied in milliseconds; timeout exit code is `137` with `timedOut: true`.

## Minimal Echo Harness

```nva
import stdlib harness as h
import stdlib json as j

running = 1
while (running == 1) {
    line = h.readLine()
    if (line == "" && h.eof() == 1) {
        running = 0
    } else {
        parsed = j.ParseJSONString(line)
        h.writeLine(j.Stringify({"id": parsed["id"], "result": parsed["method"]}))
    }
}
```

See `examples/harness/echoHarness.nva` for the full reference harness implementing JSON-RPC style ping, capabilities, metrics, echo, streaming events, job cancellation, and graceful shutdown.

## Structured Tracing

- `traceStart(name)` starts a bounded span and returns its 16-character hex span id. It creates a 32-character trace id when no context exists and records parent, start time, and operation name in the bounded 256-span ring.
- `traceEnd(spanId, status)` completes the matching span with status (for example `ok` or `error`) and records monotonic duration.
- `traceParent(header)` validates a W3C `traceparent` header (`00-<32 hex trace id>-<16 hex span id>-<2 hex flags>`) and adopts its trace and parent span context. Invalid headers return `0` without changing context.
- `traceCurrent()` returns the current W3C `traceparent` header or an empty string when no context is active.
- `traceRender()` returns deterministic JSON with trace id, current span id, and ordered span records (`seq`, `traceId`, `spanId`, `parentSpanId`, `name`, `startNs`, `endNs`, `durationNs`, `status`).
- `traceReset()` clears spans and context and returns the number of cleared spans.
- HTTP clients propagate the current `traceparent` request header; HTTP servers parse inbound `traceparent`, start an `http.request` span, and make the active span visible to handlers through `traceCurrent()`. TLS, HTTP/2, WebSocket, orchestrator, job API, and durable store operations emit spans in the same bounded ring.

## Durable WAL Store

The harness module also exposes a dependency-free append-only WAL store with checksummed records, fsync durability, compaction, and bounded cache, session, and queue primitives. All mutating operations require filesystem read and write capability bits.

- `storeOpen(rootDir)` opens or creates `wal.log` inside `rootDir`, replays committed records, rejects corrupted complete records, truncates a torn tail, and returns a positive handle or `-1`.
- `storeClose(handle)`, `storeSync(handle)`, `storeCompact(handle)`, `storeStats(handle)`, and `storeLastError()` manage durability, compaction, and bounded telemetry.
- `cacheSet(handle, key, value, ttlMs)`, `cacheGet(handle, key)`, and `cacheDelete(handle, key)` implement bounded TTL cache entries using monotonic expiration checks.
- `sessionSet(handle, key, value)`, `sessionGet(handle, key)`, and `sessionDelete(handle, key)` persist bounded session records.
- `queuePush(handle, queue, payload)`, `queueClaim(handle, queue, visibilityMs)`, `queueLastClaimId(handle)`, `queueAck(handle, id)`, and `queueNack(handle, id)` implement at-least-once queue delivery with visibility timeout and retry accounting. Limits cover 100000 entries, 512-byte keys, 1 MiB values, 64 MiB WAL files, and 256 queued messages per queue.
- Durability uses `fsync` on the WAL and parent directory during atomic compaction, checksummed records, and fail-closed corruption handling. Background threads are never created; expiry and visibility are evaluated on explicit operations.

## Crash Reports

Set `NEVAARIZE_CRASH_REPORT=1` to emit one bounded JSON crash report line on stderr after an uncaught runtime error. Reports include schema version, runtime mode, script path, redacted diagnostics, and active runtime resource limits. Set `NEVAARIZE_CRASH_DUMP=verbose` or `NEVAARIZE_CRASH_REPORT=verbose` to opt in to a bounded redacted source excerpt. Secret-like environment values such as tokens, passwords, and API keys are redacted before emission; verbose source excerpts are never included by default.
