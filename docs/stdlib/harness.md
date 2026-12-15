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
- `bytesRead()` / `BytesRead()`: Total transport bytes read since start or last reset.
- `bytesWritten()` / `BytesWritten()`: Total protocol bytes written since start or last reset.
- `linesRead()` / `LinesRead()`: Number of complete lines read.
- `resetMetrics()` / `ResetMetrics()`: Resets transport counters.

## Limits

- `NEVAARIZE_HARNESS_MAX_LINE_BYTES` sets the maximum accepted line length, default 16,777,216 bytes.
- Oversized lines never grow the destination string beyond the limit.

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

See `docs/harness/echoHarness.nva` for the full reference harness implementing JSON-RPC style ping, capabilities, metrics, echo, streaming events, job cancellation, and graceful shutdown.
