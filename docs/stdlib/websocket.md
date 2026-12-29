# `stdlib websocket`

Dedicated RFC 6455 WebSocket client and server module, cleanly separated from `stdlib http`.

```nevaarize
import stdlib websocket as ws
```

## API

- `ws.client(host, port, path, timeoutMs)` / `ws.connect(host, port, path, timeoutMs)`: opens a WebSocket client connection and performs the RFC 6455 HTTP Upgrade handshake.
- `ws.listen(port, bindAddr, timeoutMs)`: binds a WebSocket listener socket.
- `ws.accept(server)`: accepts a connection and completes the `101 Switching Protocols` handshake (dynamic `SHA-1` + `Base64` `Sec-WebSocket-Accept` in both JIT and True AOT).
- `ws.send(handle, data)`: sends a text frame (opcode `1`).
- `ws.sendBinary(handle, data)`: sends a binary frame (opcode `2`).
- `ws.recv(handle, maxBytes)`: reads and unmasks the next frame payload.
- `ws.ping(handle, data)`: sends a ping frame (opcode `9`).
- `ws.close(handle, code, reason)`: sends a close frame (opcode `8`).
- `ws.closeHandle(handle)`: closes the underlying socket handle.
- `ws.lastOpcode(handle)`: returns the opcode of the last received frame.
- `ws.lastError()`: returns the last error string.

## Example

```nevaarize
import stdlib websocket as ws

function main(): void {
    srv: int = ws.listen(8090, "127.0.0.1", 5000)
    conn: int = ws.accept(srv)
    msg: string = ws.recv(conn, 4096)
    ws.send(conn, "echo:" + msg)
    ws.close(conn, 1000, "done")
    ws.closeHandle(conn)
    ws.closeHandle(srv)
}
```
