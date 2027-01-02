# Nevaarize Standard Library Reference

## Overview

The Nevaarize standard library provides 23 native modules implemented in optimized C++26. Standard library modules require zero external package installations and are imported using the `stdlib` keyword. User modules use relative local file imports only; package managers, manifest-based acquisition, and external dependency resolution stay outside the zero-dependency core boundary.

```nva
import stdlib <moduleName> as <alias>
```

Method and member metadata is validated case-insensitively by `-grammar`; use documented names in source.

## Terminal Documentation

Explore the standard library directly from the terminal:

```bash
nevaarize docs stdlib
nevaarize docs module <moduleName>
nevaarize docs modules
nevaarize docs search <query>
```

`nevaarize docs module <name>` prints the canonical Markdown page from this directory when repository docs are available and falls back to the embedded module summary otherwise.

## Module Directory

| Module | Description | Reference Guide |
|:---|:---|:---|
| `ai` | Deep learning models, layers, activations, loss functions, optimizers, and tensor operations | [ai.md](./ai.md) |
| `task` | Task handles from async functions: spawn, await, status, isTask, and explicit task release | [task.md](./task.md) |
| `baremetal` | Linux x86-64 virtual memory, typed raw regions, CPU affinity, kernel event primitives, and zero-copy I/O | [baremetal.md](./baremetal.md) |
| `simd` | Hardware-accelerated AVX2 and AVX-512 vector mathematical reductions and linear algebra | [simd.md](./simd.md) |
| `math` | Elementary, trigonometric, logarithmic, rounding, and pseudo-random mathematical functions | [math.md](./math.md) |
| `time` | Nanosecond-precision timing, benchmarking, clock queries, and execution sleep primitives | [time.md](./time.md) |
| `io` | Buffered and unbuffered console and file input/output routines | [io.md](./io.md) |
| `http` | Hardened HTTP/1.1 server, response/request maps, bounded keep-alive client with strict framing, and runtime stats | [http.md](./http.md) |
| `json` | RFC 8259 JSON parser, serializer, RFC 6901 pointer lookup, and RFC 7396 merge patching | [json.md](./json.md) |
| `csv` | High-throughput delimiter-separated tabular data parser and formatter | [csv.md](./csv.md) |
| `edit` | Atomic surgical file editing, line ranges, batch transactions, unified diffs, and directory fsync | [edit.md](./edit.md) |
| `claw` | Web data crawling, HTML tag extraction, CSS selection, and export pipelines | [claw.md](./claw.md) |
| `codegen` | Polyglot code generation, MVP presets, CRUD builders, atomic tree scaffolding, safe `inject`, `plan`, `rollback`, `remove`, `ephemeral`, and `sweep` across 20 languages | [codegen.md](./codegen.md) ([standards](./codegenStandards.md)) |
| `string` | String manipulation, splitting, joining, repeat, UTF-8 validation, and character encoding operations | [string.md](./string.md) |
| `buffer` | Mutable byte/string buffers with reserved capacity, UTF-8 code point appends, limits, and deterministic release | [buffer.md](./buffer.md) |
| `harness` | Headless JSON transport, line framing, locked logs, structured JSON logs, metrics, and worker isolation | [harness.md](./harness.md) |
| `system` | Binary-safe file handles, filesystem metadata and mutation, environment, argv, subprocesses, and explicit exit | [system.md](./system.md) |
| `net` | TCP, UDP, and Unix domain stream sockets with capability gating | [net.md](./net.md) |
| `orchestrator` | Linux x86-64 supervised process jobs, process-group signals, bounded streaming output, timeouts, cancellation tokens, and health reporting | [orchestrator.md](./orchestrator.md) |
| `regex` | Bounded byte-oriented regular expressions with explicit step budgets | [regex.md](./regex.md) |
| `lock` | Mutexes, semaphores, channels, cancellation tokens, and 64-bit atomics | [lock.md](./lock.md) |
| `websocket` | RFC 6455 WebSocket server/client framing separated cleanly from HTTP | [websocket.md](./websocket.md) |
| `crypto` | Secure random bytes, SHA-256, HMAC-SHA-256, PBKDF2, constant-time equality, hex, and base64 | [crypto.md](./crypto.md) |

## Global Built-in Functions

The following functions are globally available in the root namespace without requiring explicit imports:

- `print(arg1, arg2, ...)`: Prints string representations of arguments separated by spaces, terminated by a newline.
- `write(arg1, arg2, ...)`: Prints string representations of arguments without a trailing newline.
- `Range(start, end)`: Generates an integer sequence `[start, end)` for use in `for` loops.
- `len(value)`: Returns the number of bytes, elements, or map entries.
- `int(value)`, `float(value)`, `str(value)`: Deterministic conversions with strict numeric-string parsing and catchable runtime errors for invalid input.
- `type(value)`: Returns the runtime type tag (`0` int, `1` float, `2` bool, `3` nil, `4` string, `5` array, `6` map, `7` struct, `8` function, `9` native function, `10` async handle).

## Map Key Semantics

Map keys support int, float, bool, string, nil, and pointer identity values. Numeric keys use language numeric coercion: int, float, and bool values with equal numeric value are the same key (`1`, `1.0`, and `true` collide; `0`, `-0.0`, and `false` collide). Strings compare by exact byte content including embedded NUL bytes. Nil and container keys remain distinct from numeric zero. Equal keys always hash identically in both the JIT map runtime and the reference evaluator.

## Resource Policy

Capacity defaults are derived in realtime by a shared `ResourceBudget` from the effective container cgroup limit or host headroom. Containers with a finite cgroup memory or CPU limit use cgroup v2/v1 metrics and ignore host `/proc/meminfo`; host installs and uncapped containers use `MemAvailable`, CPU affinity/quota, and Linux PSI pressure metrics when available. The snapshot refreshes every 500 ms by default, shrinks quickly under pressure, restores capacity smoothly when headroom recovers, keeps the last valid limits when probing fails, and marks that state stale. Explicit `NEVAARIZE_*` values override derived defaults, `0` keeps its documented unlimited or disabled meaning, and `NEVAARIZE_SMART_LIMITS=0` restores the legacy static defaults. JSON limits are read per operation. Capability masks remain monotonic: `NEVAARIZE_CAPABILITY_MASK` sets the startup ceiling, `harness.setCapabilities` only clears bits, and `orchestrator.setCapabilities(handle, mask)` assigns per-job child masks intersected with the parent mask. Child processes scrub non-allowlisted environment variables and apply `PR_SET_NO_NEW_PRIVS`, dumpability disabling, `umask 077`, core/no-file/file-size/CPU/memory/process rlimits, closed extra descriptors, and process-group timeout kills.

| Variable | Purpose | Default |
|:---|:---|:---|
| `NEVAARIZE_SMART_LIMITS` | Enable realtime derived defaults (`0` restores legacy static defaults) | `1` |
| `NEVAARIZE_RESOURCE_REFRESH_MS` | Resource probe refresh interval in milliseconds (`10..60000`) | `500` |
| `NEVAARIZE_RESOURCE_LOG` | Emit effective budget summary to stderr at startup (`1` enables) | Disabled |
| `NEVAARIZE_MAX_MEMORY_BYTES` | Tracked GC heap byte budget | Realtime cgroup or host headroom derived, with safety reserve (`0` unlimited) |
| `NEVAARIZE_MAX_PARSE_DEPTH` | Parser nesting depth limit | `16384` |
| `NEVAARIZE_MAX_CALL_DEPTH` | JIT call depth limit override | Derived from thread stack bounds |
| `NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH` | Reference evaluator call depth limit | `16384` |
| `NEVAARIZE_JSON_MAX_BYTES` | JSON payload byte limit | Unlimited |
| `NEVAARIZE_JSON_MAX_DEPTH` | JSON nesting depth limit | `512` |
| `NEVAARIZE_MAX_HANDLES` | Per-manager buffer, view, stream, socket, file, session, and orchestrator job handle limit | Derived `1024..65536` from memory headroom (`0` unlimited) |
| `NEVAARIZE_MAX_ASYNC_QUEUE` | Async thread pool queue limit | Derived `64..4096` from memory headroom (`0` unlimited) |
| `NEVAARIZE_BUFFER_MAX_BYTES` | Single buffer capacity limit | Derived `8 MiB..512 MiB` from memory headroom (`0` unlimited) |
| `NEVAARIZE_BUFFER_MAX_TOTAL_BYTES` | Aggregate buffer capacity limit | Derived `8 MiB..512 MiB` from memory headroom (`0` unlimited) |
| `NEVAARIZE_HARNESS_MAX_LINE_BYTES` | Harness line frame limit | Derived `64 KiB..16 MiB` from memory headroom (`0` unlimited) |
| `NEVAARIZE_HARNESS_MAX_JOBS` | Initial concurrent job cap | Derived `8..256` from CPU budget (`0` unlimited) |
| `NEVAARIZE_ORCHESTRATOR_MAX_JOBS` | Open orchestrator job handle cap (`0` unlimited except handle cap) | Derived `8..256` from CPU budget |
| `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL` | Explicit opt-in for unsandboxed external executables outside `/proc/self/exe`; only `1` allows | Disabled (`0`) |
| `NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES` | Per-stream captured output ceiling; non-positive restores default | `1048576` |
| `NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS` | Default per-job orchestrator execution timeout (`0` disabled) | `0` |
| `NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS` | Default graceful cancel grace before forced kill | `1000` |
| `NEVAARIZE_WORKER_MEMORY_BYTES` | Worker and child process address-space limit (`0` disables) | Derived `64 MiB..4 GiB` from memory headroom |
| `NEVAARIZE_WORKER_NOFILE` | Worker and child process `RLIMIT_NOFILE` limit | `256` |
| `NEVAARIZE_WORKER_FSIZE_BYTES` | Worker and child process `RLIMIT_FSIZE` limit | `67108864` |
| `NEVAARIZE_WORKER_MAX_PROCESSES` | Worker and child process `RLIMIT_NPROC` limit | `256` |
| `NEVAARIZE_JOB_API_MAX_CONCURRENT` | Durable job store running worker limit (`1..64`) | Derived from CPU budget (`1..64`) |
| `NEVAARIZE_JOB_API_MAX_QUEUE` | Durable job store queued job cap (`0` unlimited) | Derived from async capacity (`0` unlimited) |
| `NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS` | Default durable job timeout | `30000` |
| `NEVAARIZE_JOB_API_MAX_TIMEOUT_MS` | Maximum durable job timeout | `300000` |
| `NEVAARIZE_JOB_API_MAX_OUTPUT_BYTES` | Per-stream durable job output ceiling | `1048576` |
| `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES` | Maximum durable job script size | `262144` |
| `NEVAARIZE_JOB_API_CANCEL_GRACE_MS` | Default durable job cancellation grace | `1000` |
| `NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK` | Child capability mask intersected with parent mask | `0` |
| `NEVAARIZE_HTTP_BIND_ADDR` | HTTP server numeric IPv4/IPv6 bind address | `0.0.0.0` |
| `NEVAARIZE_HTTP_MAX_HEADER_BYTES` | HTTP request and client response header limit (`0` unlimited) | `65536` |
| `NEVAARIZE_HTTP_MAX_BODY_BYTES` | HTTP request body limit (`0` unlimited) | Derived `1 MiB..16 MiB` from memory headroom |
| `NEVAARIZE_HTTP_MAX_RESPONSE_BYTES` | HTTP client response body limit (`0` unlimited) | Derived `1 MiB..16 MiB` from memory headroom |
| `NEVAARIZE_HTTP_READ_TIMEOUT_MS` | HTTP server total request read deadline (`0` disabled) | `5000` |
| `NEVAARIZE_HTTP_WRITE_TIMEOUT_MS` | HTTP server response write deadline (`0` disabled) | `5000` |
| `NEVAARIZE_HTTP_TIMEOUT_MS` | HTTP client total request timeout | `5000` |
| `NEVAARIZE_HTTP_MAX_CONNECTIONS` | HTTP server active connection limit (`0` unlimited) | Derived `64..16384` from memory and CPU budgets |
| `NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET` | Aggregate active request body byte budget (`0` unlimited) | Derived `1 MiB..512 MiB` from memory headroom |
| `NEVAARIZE_HTTP_WORKERS` | HTTP worker thread count (`0` automatic) | Derived `2..32` from CPU budget and memory stack reserve |
| `NEVAARIZE_HTTP_KEEPALIVE_MAX_REQUESTS` | Maximum requests per server keep-alive connection | `1000` |
| `NEVAARIZE_HTTP_CLIENT_KEEPALIVE` | Enable client connection reuse (`0` disables) | `1` |
| `NEVAARIZE_HTTP_CLIENT_MAX_IDLE` | Idle client connections per thread (`0` disables; capped `64`) | `4` |
| `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS` | Idle pooled client socket expiry (`0` disables; capped `300000`) | `30000` |
| `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` | Requests before closing one pooled client connection (`0` unlimited) | `1000` |
| `NEVAARIZE_HOSTS_FILE` | Resolver hosts file override | `/etc/hosts` |
| `NEVAARIZE_RESOLV_CONF` | Resolver configuration path override | `/etc/resolv.conf` |
| `NEVAARIZE_DNS_PORT` | Resolver DNS port override | `53` |
| `NEVAARIZE_DNS_TIMEOUT_MS` | Resolver DNS query timeout override | Bounded runtime default |
| `NEVAARIZE_CAPABILITY_MASK` | Startup capability ceiling and inherited child mask (`0..15`); runtime setCapabilities is clear-only | `15` |
| `NEVAARIZE_FLOAT_REASSOC` | Enable floating-point loop reassociation (`1` opt-in; default strict IEEE-754) | Disabled |
| `NEVAARIZE_GC_VERIFY` | Enable GC invariant verification in STRESS_GC builds (`1`) | Disabled |
| `NEVAARIZE_FAIL_ALLOC_AT` | Debug-only allocation fault injection index; ignored in release | Disabled |
| `NEVAARIZE_LOG_LEVEL` | Minimum structured log level (`debug`, `info`, `warn`, `error`) | `info` |
| `NEVAARIZE_RENDER_MAX_DEPTH` | Container print recursion guard | Unlimited (cycles are detected) |
| `NEVAARIZE_RENDER_MAX_ELEMENTS` | Container print element limit | Unlimited |

### Documentation Environment

| Variable | Purpose | Default |
|:---|:---|:---|
| `NEVAARIZE_DOCS_DIR` | Explicit docs root for `nevaarize docs module <name>` canonical pages | Discovered from binary/CWD; embedded fallback |
