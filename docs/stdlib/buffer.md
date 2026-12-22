# Standard Library: `buffer`

The `buffer` module provides mutable byte buffers with amortized linear append behavior, explicit capacity control, and explicit release. Handles are opaque positive integers and are not garbage-collected, so callers should release them with `buffer.free(handle)` when finished.

```nva
import stdlib buffer as b
```

## Function Reference

- `create(initialCapacity)` / `Create(initialCapacity)`: Allocates a buffer and returns its integer handle. Returns `-1` on failure.
- `free(handle)` / `Free(handle)`: Releases the buffer. Returns `1` when released, `0` when not found.
- `clear(handle)` / `Clear(handle)`: Sets length to zero while keeping capacity. Returns `0` on success, `-1` on invalid handle.
- `reserve(handle, capacity)` / `Reserve(handle, capacity)`: Reserves capacity without changing content. Returns actual capacity or `-1`.
- `append(handle, text)` / `Append(handle, text)`: Appends a string. Returns new length in bytes or `-1`.
- `appendInt(handle, value)` / `AppendInt(handle, value)`: Appends decimal integer text.
- `appendChar(handle, codepoint)` / `AppendChar(handle, codepoint)`: Appends a UTF-8 code point. Rejects surrogates and invalid code points.
- `appendLine(handle)` / `AppendLine(handle)`: Appends a newline byte.
- `appendSpaces(handle, count)` / `AppendSpaces(handle, count)`: Appends `count` ASCII spaces.
- `length(handle)` / `Length(handle)`: Returns byte length or `-1` on invalid handle.
- `capacity(handle)` / `Capacity(handle)`: Returns capacity or `-1`.
- `getByte(handle, index)` / `GetByte(handle, index)`: Returns byte value `0..255` or `-1` when out of bounds.
- `toString(handle)` / `ToString(handle)`: Copies buffer content into an immutable Nevaarize string.
- `activeCount()` / `ActiveCount()`: Returns number of live buffer handles.

## Memory Limits

- `NEVAARIZE_BUFFER_MAX_BYTES` caps a single buffer. Smart default derives `8 MiB..512 MiB` from realtime memory headroom; explicit `0` is unlimited.
- `NEVAARIZE_BUFFER_MAX_TOTAL_BYTES` caps aggregate reserved capacity. Smart default derives `8 MiB..512 MiB` from the same budget; explicit `0` is unlimited.
- `NEVAARIZE_MAX_HANDLES` caps live buffer handles. Smart default derives `1024..65536` from memory headroom; explicit `0` is unlimited.
- `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults, where the three limits above default to unlimited.
- Geometry growth doubles capacity until the cap, avoiding quadratic append cost.
- Buffer content lives outside the GC heap and is released deterministically by `free(handle)` or process exit.

## Example

```nva
import stdlib buffer as b

out = b.create(64)
b.append(out, "status=")
b.appendInt(out, 200)
b.appendLine(out)
frame = b.toString(out)
b.free(out)
```
