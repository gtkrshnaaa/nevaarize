# Standard Library: `http`

The `http` module provides a hardened HTTP/1.1 server, request dispatcher, bounded HTTP/1.1 client, JSON helpers, and runtime server statistics. All server lifecycle and outbound request entry points require capability bit `4` (`CAP_NET`).

```nva
import stdlib http as http
```

## Server Lifecycle

- `http.Server(port)`: Creates a server handle. `port = 0` selects an ephemeral port.
- `http.Route(server, method, path, handler)`: Registers a route for a compiled handler function or static response string. The three-argument form `http.Route(method, path, handler)` uses a default server handle. A route path ending in `*` is a suffix wildcard prefix match (for example `/v1/jobs/*`); the full request path remains available in `req["path"]`.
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

## Server Hardening

The server is bounded by safe defaults that can be overridden through environment variables:

- `NEVAARIZE_HTTP_BIND_ADDR` (default `0.0.0.0`): Numeric IPv4/IPv6 bind address.
- `NEVAARIZE_HTTP_MAX_HEADER_BYTES` (default `65536`): Request header limit, `0` disables the limit.
- `NEVAARIZE_HTTP_MAX_BODY_BYTES` (default `16777216`): Request body limit, `0` disables the limit.
- `NEVAARIZE_HTTP_READ_TIMEOUT_MS` (default `5000`): Total request read deadline, `0` disables the deadline.
- `NEVAARIZE_HTTP_WRITE_TIMEOUT_MS` (default `5000`): Response write deadline, `0` disables the deadline.
- `NEVAARIZE_HTTP_MAX_CONNECTIONS` (default `1024`): Maximum active connections, `0` disables the limit. Excess connections receive `503`.

The request parser rejects malformed request lines, invalid header names or control characters, conflicting duplicate `Content-Length`, simultaneous `Content-Length` and `Transfer-Encoding`, and transfer encodings other than `chunked`. Rejected requests receive `400`, `413`, `431`, `408`, or `503` with safe fixed bodies. Responses use HTTP/1.1 with `Content-Length` and keep-alive bounded by `NEVAARIZE_HTTP_KEEPALIVE_MAX_REQUESTS`; HTTP/1.0 and explicit `Connection: close` requests receive `Connection: close`.

## Runtime Statistics

`http.Stats(server)` returns a map with:

- `accepted`, `active`, `completed`, `rejected`
- `parseErrors`, `handlerErrors`
- `bytesIn`, `bytesOut`
- `maxConnections`, `maxHeaderBytes`, `maxBodyBytes`, `readTimeoutMs`, `writeTimeoutMs`

## Outbound Client

- `http.Get(url)`: Executes a bounded GET request and returns a response map.
- `http.Post(url, body, contentType)`: Executes a POST request with an optional content type.
- `http.Request(method, url, headers, body, timeoutMs)`: Executes a custom bounded request.

Response maps contain `status`, `statusText`, `body`, `headers` (lowercase names), and `error`. Network failures return `status = 0` with a non-empty `error`. The client supports plain `http://` URLs, numeric IPv4/IPv6 and resolved hostnames, custom request headers, chunked response decoding, `Content-Length` validation, per-request timeouts, and `NEVAARIZE_HTTP_MAX_RESPONSE_BYTES` (default `16777216`, `0` disables the limit). The default request timeout is `NEVAARIZE_HTTP_TIMEOUT_MS` (default `5000`).

### Client Connection Reuse

The client keeps a bounded thread-local pool of idle keep-alive connections keyed by host and port. Reusable responses use strict `Content-Length`, chunked, or bodyless framing; close-delimited and `Connection: close` responses close the socket. Stale pooled sockets are detected before reuse and a stale failure retries once only for idempotent methods.

- `NEVAARIZE_HTTP_CLIENT_KEEPALIVE` (default enabled, `0` disables): Controls keep-alive pooling and sends `Connection: close` when disabled.
- `NEVAARIZE_HTTP_CLIENT_MAX_IDLE` (default `4`, capped `64`, `0` disables): Maximum idle connections retained per thread.
- `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS` (default `30000`, capped `300000`, `0` disables expiry): Idle pooled socket lifetime.
- `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` (default `1000`, `0` unlimited): Requests served on one pooled connection before closing it.

### Client Response Framing

The client rejects conflicting `Transfer-Encoding` and `Content-Length`, duplicate `Content-Length`, unsupported transfer codings, malformed status lines or headers, response headers exceeding `NEVAARIZE_HTTP_MAX_HEADER_BYTES`, truncated bodies, and unexpected trailing bytes. A request retries once on a stale pooled connection only for idempotent methods (`GET`, `HEAD`, `OPTIONS`, `TRACE`, `PUT`, `DELETE`). Response maps remain compatible with existing callers.

`https://` and other schemes are rejected explicitly. Deploy a TLS-terminating reverse proxy in front of Nevaarize for public traffic, matching the built-in zero-dependency Linux runtime. The client does not implement redirects, automatic compression decoding, or streaming bodies.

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
