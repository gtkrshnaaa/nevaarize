# Standard Library: `http`

The `http` module provides a hardened HTTP/1.1 server, request dispatcher, bounded HTTP/1.1 client, JSON helpers, and runtime server statistics. All server lifecycle and outbound request entry points require capability bit `4` (`CAP_NET`).

```nva
import stdlib http as http
```

## Server Lifecycle

- `http.Server(port)`: Creates a server handle. `port = 0` selects an ephemeral port.
- `http.UnixServer(path)`: Creates a server handle bound to a Unix-domain stream socket path; stale socket paths are replaced on bind and removed on shutdown.
- `http.Route(server, method, path, handler)`: Registers a route for a compiled handler function or static response string. The three-argument form `http.Route(method, path, handler)` uses a default server handle. A route path ending in `*` is a suffix wildcard prefix match (for example `/v1/jobs/*`); path segments beginning with `:` capture one non-empty segment into `req["params"]`. The full request path remains available in `req["path"]`.
- `http.Use(server, handler)`: Registers a middleware handler that runs in registration order before dynamic routes. Return `http.Next()` to continue, or return any response value to short-circuit the request.
- `http.Next()`: Returns the middleware continue sentinel.
- `http.Listen(server)`: Binds the listener and blocks serving requests.
- `http.ListenAsync(server)`: Binds synchronously and serves on the managed background thread pool. Returns the bound port.
- `http.Port(server)`: Returns the bound port.
- `http.Stop(server)`: Stops accepting connections, unregisters the handle, waits for active client handlers to finish, and returns `1`.
- `http.Stats(server)`: Returns a snapshot map of runtime counters and configured limits.

### Request Map

A compiled route handler receives a map with these keys:

- `method`: Uppercase HTTP method string.
- `path`: Request path before the query string.
- `body`: Binary-safe request body string with chunked decoding applied.
- `headers`: Map of lowercase header names to trimmed string values.
- `query`: Map of percent-decoded query keys and values (`+` decodes to space).
- `params`: Map of declared path parameter names to matched path segments.

### Response Map

Handlers can return a plain string, number, boolean, or map using the compatibility rules, or explicitly build a response with:

```nva
http.Response(status, headers, body)
```

- `status` must be an integer in `100..599`.
- `headers` is a map of valid HTTP header names to values without CR, LF, or NUL.
- `body` may be a string, or a map, array, number, boolean, or nil serialized as JSON.
- If no `Content-Type` is provided, string bodies default to `text/plain` and JSON bodies default to `application/json`.
- A thrown handler exception produces `500` with a valid escaped JSON error object.

```nva
function handleUser(req) {
    hdr = req["headers"]
    q = req["query"]
    return http.Response(200, {
        "Content-Type": "application/json",
        "X-Request-Id": hdr["x-request-id"]
    }, {"name": q["name"], "trace": hdr["x-trace-id"]})
}
```

### Bounded Streaming Responses

Inside a dynamic route handler, the following APIs stream chunked responses over the active connection:

- `http.StreamStart(status, headers)`: Starts a chunked HTTP/1.1 response and returns a positive stream handle or `-1`. `Content-Length`, `Transfer-Encoding`, and `Connection` request headers are ignored; the server always emits `Transfer-Encoding: chunked` and `Connection: close`. `Content-Type` defaults to `text/plain`.
- `http.StreamWrite(handle, data)`: Writes one non-empty chunk using HTTP chunked framing with write-deadline and backpressure handling. Returns bytes written, `0` for empty data, or `-1` on invalid handle, timeout, abort, or response-size limit.
- `http.StreamEvent(handle, event, data, id)`: Writes one server-sent-events chunk formatted as `event:` when non-empty, `id:` when non-empty, one or more `data:` lines split on newlines, and a terminating blank line.
- `http.StreamEnd(handle)`: Writes the final `0\r\n\r\n` chunk and returns `1` or `0`.

A started stream suppresses the normal handler response body. If the handler throws or returns without ending the stream, the stream scope finalizes or abandons it during request cleanup. Client disconnects and write deadlines abort the stream without poisoning the server worker.

### Cookies and Multipart

- `http.CookieParse(header)`: Parses a `Cookie` request header into a map of cookie names to values.
- `http.CookieSerialize(name, value, attributes)`: Serializes a valid cookie with optional `Path`, `Domain`, `Max-Age`, `Expires`, `SameSite` (`Strict`, `Lax`, `None`), `HttpOnly`, and `Secure` attributes. Invalid names, values, or attributes raise a catchable runtime error.
- `http.ParseMultipart(body, contentType)`: Parses `multipart/form-data` into an array of maps with `name`, `filename`, `contentType`, and `data`. Boundary syntax, part count (1024), and body-size limits fail closed with a catchable runtime error.

### Native TLS 1.3

- `http.TlsConnect(host, port, caFile, serverName, alpnCsv)` connects with bounded TLS 1.3 using X25519 key shares, certificate-chain verification, SNI, and ALPN. `https://` client URLs are supported through the TLS transport.
- `http.TlsListen(port, certFile, keyFile, alpnCsv, bindAddr)` creates a bounded TLS 1.3 listener; `http.TlsAccept(server)` accepts and completes the handshake.
- `http.TlsRead(handle, maxBytes)`, `http.TlsWrite(handle, data)`, `http.TlsClose(handle)`, `http.TlsAlpn(handle)`, and `http.TlsLastError()` expose bounded record I/O and negotiated ALPN state. Handshake and record sizes, certificate chains, key shares, and renegotiation frames are bounded and fail closed.

### Native HTTP/2 and WebSocket

- `http.H2Get(url, caFile, timeoutMs)` performs a bounded HTTP/2 over TLS/ALPN request and returns `{status, body, protocol, error}`. `http.H2Serve(port, certFile, keyFile, body, maxRequests, bindAddr)` serves bounded HTTP/2 frames with SETTINGS, PING, WINDOW_UPDATE, GOAWAY, RST_STREAM, and header-size limits.
- `http.WsClient(host, port, path, timeoutMs)`, `http.WsListen(port, bindAddr, timeoutMs)`, `http.WsAccept(server)`, `http.WsSend(handle, data)`, `http.WsSendBinary(handle, data)`, `http.WsRecv(handle, maxBytes)`, `http.WsPing(handle, data)`, `http.WsClose(handle, code, reason)`, `http.WsCloseHandle(handle)`, `http.WsLastOpcode(handle)`, and `http.WsLastError()` implement RFC 6455 handshake validation, masking, fragmentation, ping/pong, close frames, UTF-8 validation, and 1 MiB frame/2 MiB message limits.
- HTTP/3 and QUIC remain explicit future boundaries. Database, cache, queue wire drivers, and external service SDKs remain sidecar integrations; the durable embedded WAL store in `harness` is separate from wire-compatible external servers.

## Server Hardening

The server is bounded by safe defaults that are derived in realtime from the active container cgroup or host headroom and can be overridden through environment variables. Explicit values win; `0` disables a supported limit, and `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults.

- `NEVAARIZE_HTTP_BIND_ADDR` (default `0.0.0.0`): Numeric IPv4/IPv6 bind address.
- `NEVAARIZE_HTTP_MAX_HEADER_BYTES` (default `65536`): Request header limit, `0` disables the limit.
- `NEVAARIZE_HTTP_MAX_BODY_BYTES` (derived default `1 MiB..16 MiB`): Request body limit, `0` disables the limit.
- `NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET` (derived default `1 MiB..512 MiB`): Aggregate active request body byte budget, `0` disables the limit. Concurrent bodies beyond the budget receive `503`.
- `NEVAARIZE_HTTP_READ_TIMEOUT_MS` (default `5000`): Total request read deadline, `0` disables the deadline.
- `NEVAARIZE_HTTP_WRITE_TIMEOUT_MS` (default `5000`): Response write deadline, `0` disables the deadline.
- `NEVAARIZE_HTTP_MAX_CONNECTIONS` (derived default `64..16384`): Maximum active connections from memory and CPU headroom, `0` disables the limit. Excess connections receive `503`.
- `NEVAARIZE_HTTP_WORKERS` (`0` automatic): Worker count derived from CPU budget and stack memory reserve (`2..32`), or an explicit positive override.

The request parser rejects malformed request lines, invalid header names or control characters, conflicting duplicate `Content-Length`, simultaneous `Content-Length` and `Transfer-Encoding`, and transfer encodings other than `chunked`. Rejected requests receive `400`, `413`, `431`, `408`, or `503` with safe fixed bodies. Responses use HTTP/1.1 with `Content-Length` and keep-alive bounded by `NEVAARIZE_HTTP_KEEPALIVE_MAX_REQUESTS`; HTTP/1.0 and explicit `Connection: close` requests receive `Connection: close`.

## Runtime Statistics

`http.Stats(server)` returns a map with:

- `accepted`, `active`, `completed`, `rejected`
- `parseErrors`, `handlerErrors`
- `bytesIn`, `bytesOut`
- `maxConnections`, `maxHeaderBytes`, `maxBodyBytes`, `maxResponseBytes`
- `activeBodyBytes`, `activeBodyBudget`, `workers`
- `readTimeoutMs`, `writeTimeoutMs`
- `memoryBudgetBytes`, `bufferMaxBytes`, `bufferMaxTotalBytes`, `asyncQueueLimit`, `maxHandles`
- `smartLimits`, `budgetSource`, `staleBudget`
- `budgetSource` is `0` unknown, `1` host, `2` cgroup v2, or `3` cgroup v1. `staleBudget` is `1` when the last probe failed and the last valid limits are retained.

## Outbound Client

- `http.Get(url)`: Executes a bounded GET request and returns a response map.
- `http.Post(url, body, contentType)`: Executes a POST request with an optional content type.
- `http.Request(method, url, headers, body, timeoutMs)`: Executes a custom bounded request.

Response maps contain `status`, `statusText`, `body`, `headers` (lowercase names), and `error`. Network failures return `status = 0` with a non-empty `error`. The client supports plain `http://` URLs, numeric IPv4/IPv6 and resolved hostnames, custom request headers, chunked response decoding, `Content-Length` validation, per-request timeouts, and `NEVAARIZE_HTTP_MAX_RESPONSE_BYTES` (derived default `1 MiB..16 MiB`, `0` disables the limit). The default request timeout is `NEVAARIZE_HTTP_TIMEOUT_MS` (default `5000`).

### Client Connection Reuse

The client keeps a bounded thread-local pool of idle keep-alive connections keyed by host and port. Reusable responses use strict `Content-Length`, chunked, or bodyless framing; close-delimited and `Connection: close` responses close the socket. Stale pooled sockets are detected before reuse and a stale failure retries once only for idempotent methods.

- `NEVAARIZE_HTTP_CLIENT_KEEPALIVE` (default enabled, `0` disables): Controls keep-alive pooling and sends `Connection: close` when disabled.
- `NEVAARIZE_HTTP_CLIENT_MAX_IDLE` (default `4`, capped `64`, `0` disables): Maximum idle connections retained per thread.
- `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS` (default `30000`, capped `300000`, `0` disables expiry): Idle pooled socket lifetime.
- `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` (default `1000`, `0` unlimited): Requests served on one pooled connection before closing it.

### Client Response Framing

The client rejects conflicting `Transfer-Encoding` and `Content-Length`, duplicate `Content-Length`, unsupported transfer codings, malformed status lines or headers, response headers exceeding `NEVAARIZE_HTTP_MAX_HEADER_BYTES`, truncated bodies, and unexpected trailing bytes. A request retries once on a stale pooled connection only for idempotent methods (`GET`, `HEAD`, `OPTIONS`, `TRACE`, `PUT`, `DELETE`). Response maps remain compatible with existing callers.

`https://` URLs use the native TLS 1.3 transport with certificate verification and bounded record handling; other schemes are rejected. The client does not implement redirects, automatic compression decoding, or streaming request bodies.

## Web Server Example

```nva
import stdlib http as http

server = http.Server(8080)
function handleRoot(req) {
    return http.Response(200, {"Content-Type": "text/plain"}, "Nevaarize service running")
}
http.Route(server, "GET", "/", handleRoot)
http.Listen(server)
```

During shutdown, call `system.waitSignal(timeoutMs)` and then `http.Stop(server)` to drain active requests cleanly. See `docs/internals/backend-guide.md` for the production deployment contract.
