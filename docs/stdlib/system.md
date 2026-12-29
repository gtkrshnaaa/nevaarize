# Standard Library: `system`

The `system` module exposes binary-safe file handles, filesystem operations, environment access, command-line arguments, process spawning, and explicit process exit.

```nva
import stdlib system as sys
```

## File Handles

File handles are opaque positive integers. All read and write operations preserve embedded NUL bytes and arbitrary binary data.

- `fileOpen(path, mode)`: Opens a file and returns a handle, or `-1` on failure. Modes: `0` read-only, `1` write-create-truncate, `2` write-create-append, `3` read-write-create.
- `fileRead(handle, count)`: Reads up to `count` bytes, or reads until EOF when `count < 0`. Returns a string.
- `fileWrite(handle, data)`: Writes raw bytes and returns bytes written or `-1`.
- `fileSeek(handle, offset, whence)`: Seeks with `whence` `0` (start), `1` (current), or `2` (end). Returns the new offset or `-1`.
- `fileFlush(handle)`: Flushes file data with `fsync`. Returns `1` or `0`.
- `fileClose(handle)`: Closes and removes the handle. Returns `1` or `0`.

## Filesystem Operations

- `fileExists(path)`, `isFile(path)`, `isDir(path)`: Return `1` or `0`.
- `fileSize(path)`: Returns byte size or `-1`.
- `listDir(path)`: Returns a sorted array of directory entry names.
- `walk(path)`: Recursively walks `path` and returns an array of file paths (bounded at 50,000 entries). Requires filesystem read capability (`1`).
- `glob(pattern)`: Recursively matches files against `*`, `?`, or `**` wildcard patterns. Requires filesystem read capability (`1`).
- `copy(src, dst)` / `move(src, dst)`: Copies or moves a file.
- `tempDir()` / `tempFile(prefix)`: Returns the system temp directory or creates a unique temporary file.
- `readLines(path)` / `writeAtomic(path, content)`: Reads a file into an array of lines, or writes atomically.
- `join(base, child)`, `dirname(path)`, `basename(path)`, `ext(path)`, `normalize(path)`, `abs(path)`: Cross-step path manipulation helpers.
- `which(program)`: Searches `PATH` (or resolves an explicit path containing `/`) for an executable regular file and returns its normalized path or `""`.
- `capture(program, argsArray, timeoutMs)`: Runs a program without stdin and returns `{ exitCode, timedOut, stdout, stderr }`.
- `mkdir(path)` / `mkdirAll(path)`: Create one directory or a full parent chain.
- `remove(path)` / `removeAll(path)`: Remove one entry or recursively remove a tree.
- `rename(oldPath, newPath)`: Renames or moves an entry.
- `cwd()`: Returns the current working directory.
- `chdir(path)`: Changes the working directory.

## Environment, Arguments, and Processes

- `args()` / `argv()`: Returns command-line arguments passed after the script path as an array of strings.
- `parseArgs(argsArray)`: Parses positional arguments, long flags (`--flag`, `--no-flag`, `--key=value`), short flags (`-f`, `-qh`), `--help`/`-h`, and `--` end-of-options into `{ positionals, flags, help, error }`.
- `parseCommand(argsArray, commandSpecs)`: Parses a subcommand-style CLI invocation against a map of `{ commandName: description }`, supporting `--key value` in addition to `--key=value`, `--flag`, `--no-flag`, short flags, `--help`/`-h`, and `--`. Returns `{ command, args, flags, help, known, error }`.
- `formatHelp(appName, description, commandSpecs)`: Formats deterministic, sorted, column-aligned usage and command help text.
- `env(name)` / `getEnv(name)`: Reads an environment variable when the environment capability bit is set.
- `setEnv(name, value)`: Sets an environment variable when the environment capability bit is set.
- `pid()`: Returns the current process identifier.
- `waitSignal(timeoutMs)`: Installs async-signal-safe handlers for `SIGINT`, `SIGTERM`, and `SIGHUP` on first use and waits up to `timeoutMs` milliseconds (`0` immediate check, negative waits indefinitely). Returns the received signal number, `0` on timeout, or `-1` when signal setup fails. Call this before starting listeners so shutdown requests are captured reliably.
- `exit(code)`: Terminates the process explicitly with `code & 0xFF`.
- `runProcess(program, argsArray, input, timeoutMs)`: Executes a program in its own process group with piped stdin, stdout, and stderr. The child receives a scrubbed allowlist environment plus the effective capability mask, applies `PR_SET_NO_NEW_PRIVS`, disables dumpability, sets `umask 077`, zeroes core dumps, applies bounded CPU/memory/file-size/file-descriptor/process rlimits, and closes extra descriptors. Returns a map with `exitCode`, `timedOut`, `stdout`, and `stderr`. A timeout kills the process group, returns exit code `137`, and sets `timedOut` to `true`.

## Capabilities

- Read operations require capability bit `1`.
- Write operations require capability bit `2`.
- Environment operations require capability bit `8`.
- Process spawning requires capabilities `1` and `2`.

## Resource Policy

- `NEVAARIZE_MAX_HANDLES` limits live file handles when non-zero; the smart default derives `1024..65536` from memory headroom and explicit `0` is unlimited.
- `NEVAARIZE_MAX_MEMORY_BYTES` limits tracked GC heap bytes when non-zero; the smart default derives from realtime cgroup or host headroom with a safety reserve.
- `NEVAARIZE_WORKER_MEMORY_BYTES` optionally sets an address-space limit for worker children; the smart default derives `64 MiB..4 GiB` from memory headroom (`0` disables).
- `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults, and `system.setEnv` refreshes the resource budget immediately after a successful environment update.

## Example

```nva
import stdlib system as sys

handle = sys.fileOpen("/tmp/data.bin", 3)
sys.fileWrite(handle, "a\0b")
sys.fileSeek(handle, 0, 0)
bytes = sys.fileRead(handle, -1)
sys.fileClose(handle)
sys.remove("/tmp/data.bin")
print(len(bytes))
```
