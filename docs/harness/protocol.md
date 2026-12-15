# Headless JSON Harness Protocol 1.0

## Transport

- Default transport is newline-delimited JSON frames over `stdin` and `stdout`.
- Unix domain socket transport: set `HARNESS_TRANSPORT=unix` and `HARNESS_SOCKET_PATH=/path.sock`. The reference harness listens, accepts one client, and serves identical NDJSON frames until client EOF or shutdown.
- HTTP adapter transport: `examples/harness/httpHarness.nva` serves `POST /rpc` with one JSON request body per request and returns one JSON response body. Streaming event methods remain NDJSON only.
- Each frame is one compact JSON object followed by a single LF byte.
- `stdout` carries protocol frames only. Diagnostics must use `stderr` or `harness.log`.
- Frame size can be capped by setting `NEVAARIZE_HARNESS_MAX_LINE_BYTES` (default `0`, unlimited). Oversized frames are drained and reported with error code `-32700` and message `frame_too_large`.
- JSON is parsed strictly with UTF-8 validation. Nesting depth defaults to 512 (`NEVAARIZE_JSON_MAX_DEPTH`) and payload size is unlimited by default (`NEVAARIZE_JSON_MAX_BYTES=0`).
- `json.StreamCreate`, `StreamFeed`, `StreamFinish`, `StreamStatus`, `StreamValue`, and `StreamError` expose stateful chunked parsing for custom transports; `json.ScanToken` exposes zero-copy byte offsets and `incomplete` status at chunk boundaries.

## Request Envelope

```json
{"jsonrpc":"2.0","id":1,"method":"echo","params":{"text":"hello"}}
```

- `id` is optional for notifications and echoed unchanged in responses.
- `method` is a non-empty string. Missing method returns `-32600`.
- `params` is optional and defaults to an empty object.

## Success Response

```json
{"id":1,"jsonrpc":"2.0","result":{"text":"hello"}}
```

## Error Response

```json
{"error":{"code":-32700,"message":"JSON error at byte 4: expected object key string"},"id":null,"jsonrpc":"2.0"}
```

Error codes used by the reference harness:

- `-32700`: parse error, invalid UTF-8, trailing data, depth limit, or oversized frame.
- `-32600`: invalid request envelope.
- `-32601`: unknown method.

## Server-initiated Events

Methods may emit zero or more notification frames before the final response. Notifications omit `id` and include `method` plus `params`.

```json
{"jsonrpc":"2.0","method":"event.chunk","params":{"id":4,"seq":1,"data":"first"}}
```

The final response for the same request id follows all notifications for that request.

## Reference Methods

- `system.ping`: returns `{"ok":1,"protocol":"1.0"}`.
- `system.capabilities`: returns supported methods and protocol version.
- `system.metrics`: returns request, line, byte read, and byte written counters.
- `system.shutdown`: emits success response and terminates cleanly with exit code 0.
- `echo`: returns `params` unchanged.
- `stream.echo`: emits two `event.chunk` notifications and a final `{"streamed":2,"requestId":id}` result.
- `job.cancel`: accepts `params.jobId` and returns `{"cancelled":1,"jobId":...}` when active, otherwise `0`.
- `job.setMaxConcurrent`: accepts `params.maxJobs` and sets active job cap; excess submits fail with error code `-32000` and message `overloaded`.
- `job.submit`: accepts `params.jobId` and `params.steps`; emits `event.job` progress notifications and finally a `completed` or `cancelled` notification.
- `session.create` / `session.close`: accept `params.id` and manage native session registry entries.

## Lifecycle Contract

- EOF on `stdin` exits cleanly with status 0.
- Empty lines are treated as parse errors unless the client uses `system.shutdown` or closes input.
- Malformed frames never terminate the process; the next frame is processed normally.
- Every response or event is one complete locked write, so concurrent handlers cannot interleave bytes.
- All strings and field names use strict camelCase identifiers in Nevaarize source; wire field names follow the JSON-RPC style defined above.

## Verification

Run `./scripts/test.sh harness` to execute unit tests including stateful JSON streaming and string views, protocol roundtrip tests, streaming event ordering, job backpressure and cooperative cancellation, Unix socket transport, HTTP adapter transport, worker isolation and timeout containment, capability sandbox tests, invalid UTF-8 rejection, depth/trailing data rejection, oversized frame recovery, and clean EOF/shutdown tests inside the Docker sandbox.
