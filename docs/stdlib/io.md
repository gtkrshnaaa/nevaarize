# Standard Library: `io`

The `io` module provides system input and output operations across standard terminal streams and filesystem descriptors.

```nva
import stdlib io as io
```

## Function Reference

- `io.Println(arg1, arg2, ...)`: Formats and writes values to standard output separated by single spaces, followed by a trailing newline. The lowercase statement form `io.print(...)` is also supported.
- `io.Write(arg1, arg2, ...)`: Writes values to standard output without appending a newline.
- `io.Input(prompt)`: Displays a prompt string and blocks waiting for user text entry on standard input. Returns the entered line as a string.
- `io.ReadLine()`: Reads one line from standard input.
- `io.ReadFile(path)`: Reads a complete file in binary mode; embedded NUL bytes and all byte values are preserved. Returns an empty string when denied or unreadable. Requires filesystem read capability (`1`).
- `io.WriteFile(path, content)` / `io.AppendFile(path, content)`: Write or append raw bytes to a file. Return `1` on success and `0` on failure or capability denial. Require filesystem write capability (`2`).
- `io.FileExists(path)`: Returns `1` when the path exists and filesystem read capability is enabled, otherwise `0`.

## Capability and Path Notes

- File operations resolve relative paths from the calling source file directory.
- Denied or unreadable file reads return an empty string; denied writes return `0` without throwing.

## Terminal Interaction Example

```nva
import stdlib io as io

io.Write("Nevaarize: ")
name = io.Input("")
io.Println("Welcome to Nevaarize,", name)
```
