# Nevaarize Runtime Contract

This document freezes the observable semantics of valid Nevaarize programs on the supported execution target. It is the reference contract for the native JIT, the unoptimized JIT mode, and the C++ reference evaluator. Syntax, keywords, and program surface are unchanged by this contract.

## 1. Supported Target

- Operating system: Linux on x86-64.
- Compiler baseline: x86-64-v2 (SSE4.2, POPCNT, CMPXCHG16B).
- Execution environment: a process permitted to map writable memory and switch it to executable memory, with normal Linux process, file, network, and thread syscalls available.
- Standalone release builds are statically linked against the system runtime. Hostname resolution is implemented by the built-in dependency-free resolver instead of glibc NSS plugins: numeric IPv4/IPv6 literals, `localhost`, `/etc/hosts` entries, and UDP DNS A/AAAA queries to nameservers from `/etc/resolv.conf` are supported with bounded timeouts and validated response parsing. Test and deployment overrides: `NEVAARIZE_HOSTS_FILE`, `NEVAARIZE_RESOLV_CONF`, `NEVAARIZE_DNS_PORT`, and `NEVAARIZE_DNS_TIMEOUT_MS`.
- Resource availability is derived in realtime by the shared resource budget. A finite cgroup memory or CPU limit uses cgroup v2/v1 metrics and ignores host `/proc/meminfo`; host installs and uncapped containers use `MemAvailable`, CPU quota/affinity, and Linux PSI pressure metrics when available. The budget reserves headroom for kernel, allocator, JIT, thread stack, and fragment costs, refreshes every 500 ms by default, shrinks immediately under pressure, restores capacity smoothly when headroom recovers, retains the last valid limits on probe failure, and marks stale state. Explicit `NEVAARIZE_*` overrides and `0` semantics remain exact, and `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults. Stack bounds, process file descriptor limits, and kernel limits still apply. Exceeding a derived or explicit budget produces a deterministic Nevaarize error, `413`, `503`, or a catchable OOM rather than silent corruption.

Anything outside this target is outside the contract. In particular, the JIT does not promise execution on non-Linux systems, non-x86-64 CPUs, or CPUs missing x86-64-v2 instructions.

## 2. Scalar Semantics

### 2.1 Integers

- Integers are signed 64-bit two's-complement values.
- `+`, `-`, `*`, unary `-`, and bitwise operators wrap modulo 2^64.
- Integer `/` truncates toward zero. Integer `%` has the sign of the dividend.
- Division or modulo by zero, and `INT64_MIN / -1` or `INT64_MIN % -1`, are runtime errors that can be caught by `try/catch` when raised inside protected code.
- Shifts mask the shift count with `& 63`. Right shift is logical on the 64-bit pattern, matching the evaluator oracle.
- Comparisons return `0` or `1` with type tag `INT`.

### 2.2 Floats

- Floats are IEEE-754 binary64 values. Positive zero, negative zero, infinities, NaNs, and subnormals use their native bit patterns.
- Scalar `+`, `-`, `*`, `/`, and comparisons use IEEE-754 binary64 operations without fast-math flags.
- Floating-point operations preserve source-order sequential IEEE-754 binary64 rounding by default in optimized JIT, no-opt JIT, and the reference evaluator. Accumulator loops are not reassociated unless the explicit optimization switch `NEVAARIZE_FLOAT_REASSOC=1` is set.
- When `NEVAARIZE_FLOAT_REASSOC=1` is set, recognized pure additive accumulator loops (`acc = acc + constant`) may use packed or independent accumulators and merge partial sums after the loop. This opt-in mode is defined to permit reassociation and is not bit-exact sequential rounding; it exists only for workloads that explicitly accept fast-math accumulation latitude.
- All other scalar floating expression evaluation follows the left-to-right order of the AST in every mode.

### 2.3 Booleans and Nil

- Booleans have type tag `BOOL` and value `0` or `1`.
- Nil has type tag `NIL` and value `0`.
- Truthiness: integer zero, boolean false, nil, and float zero (including `-0.0`) are false; all other values are true.

### 2.4 Strings

- Strings are immutable UTF-8 byte sequences with an explicit length, so embedded NUL bytes are preserved.
- Concatenation and conversion allocate a new string. Two equal string contents behave as equal values for comparison, map keys, and joining.
- `len`, indexing, slicing, and standard-library string functions operate on byte offsets unless a function explicitly documents UTF-8 code points.
- Invalid or out-of-range string operations follow the standard-library contract: they throw a catchable runtime error or return the documented empty/default result where the function specifies one.

### 2.5 Arrays, Maps, and Structs

- Arrays are ordered mutable containers. `push`, `pop`, indexing, and resizing preserve element order. Reallocation may move storage; all aliases are forwarded through the runtime forwarding metadata or updated by the generated code. Existing aliases observe the same logical array.
- Array element types are numeric or mixed as represented by the element type tag byte (`0` INT, `1` FLOAT, `2` BOOL, `3` NIL, `4` STRING, `5` ARRAY, `6` MAP, `7` STRUCT, `254` packed int32, `255` mixed).
- Maps are mutable key/value tables with open addressing and tombstones. Numeric keys compare numerically across int, float, and bool key tags; NaN keys canonicalize to one NaN key class; string keys compare by byte content.
- Structs have a compile-time field layout. Constructors evaluate field initializers left-to-right. Member reads and writes address the field at its declared offset for the struct type; unknown fields and member access on nil are runtime errors.
- Reference values are non-moving during collection. The collector is mark-sweep and never relocates a live object.

### 2.6 HTTP and Service Operations

- `http.Server` request maps expose `method`, `path`, `body`, lowercase `headers`, and percent-decoded `query` entries. `http.Response(status, headers, body)` creates explicit status, validated header, and text or JSON response envelopes; thrown handlers return escaped JSON `500` responses.
- HTTP server defaults are bounded and environment-aware: 65536 header bytes, 5000 ms read deadline, 5000 ms write deadline, derived `1 MiB..16 MiB` request and response body limits, derived `1 MiB..512 MiB` aggregate active body budget, derived `64..16384` active connections, and derived `2..32` workers. Excess connections or active bodies receive `503` overload rejection. All limits are configurable through the documented `NEVAARIZE_HTTP_*` environment variables; explicit values override derived defaults and `0` disables the corresponding limit.
- The HTTP request parser rejects malformed request lines, invalid header tokens/values, conflicting duplicate `Content-Length`, simultaneous `Content-Length`/`Transfer-Encoding`, and unsupported transfer encodings.
- `http.Request(method, url, headers, body, timeoutMs)` is bounded by the deadline and `NEVAARIZE_HTTP_MAX_RESPONSE_BYTES`, reuses bounded thread-local keep-alive connections by default, and enforces strict incremental response framing. Plain `http://` and native TLS 1.3 `https://` are supported with certificate verification, SNI, ALPN, and bounded record and handshake limits. Existing `http.Get` and `http.Post` use the same bounded client path and return `status`, `statusText`, `body`, lowercase `headers`, and `error`.
- `system.waitSignal(timeoutMs)` installs async-signal-safe `SIGINT`/`SIGTERM`/`SIGHUP` handlers and returns the received signal, `0` on timeout, or `-1` on setup failure so servers can call `http.Stop` for graceful draining.
- `harness.logEvent` emits locked JSON log lines on `stderr` with `NEVAARIZE_LOG_LEVEL` filtering. `harness.metricAdd`/`metricSet`/`metricGet`/`metricRender`/`metricReset` provide thread-safe integer metrics and deterministic Prometheus text output. `harness.traceStart`/`traceEnd`/`traceParent`/`traceCurrent`/`traceRender`/`traceReset` maintain a bounded 256-span W3C traceparent ring propagated across HTTP, TLS, HTTP/2, WebSocket, orchestrator, job API, and durable store operations.
- `crypto` provides binary-safe secure random bytes, SHA-256/SHA-512, HMAC, PBKDF2/HKDF, ChaCha20-Poly1305 AEAD, constant-time equality, strict hex/base64/base64url, X25519, P-256 ECDSA, Ed25519, and bounded ASN.1/X.509 validation. Native TLS 1.3 uses these primitives. Malformed encodings, DER, key lengths, and out-of-range derivation parameters fail closed.

- Opt-in Linux OS sandboxing for orchestrator and harness worker children uses user, mount, PID, network, UTS, IPC, and cgroup namespaces, a minimal read-only `pivot_root` rootfs with tmpfs scratch, seccomp-BPF syscall denial, and delegated cgroup v2 limits through `NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT`. Setup failures exit closed without running the target program, and staging directories and cgroups are removed on exit, timeout, cancellation, or close.
- The harness WAL store provides checksummed append-only cache, session, and queue records with fsync, atomic compaction, torn-tail recovery, corruption rejection, TTL expiry, visibility timeout, ack/nack, and bounded entry/value/file limits. Crash reports are opt-in through `NEVAARIZE_CRASH_REPORT=1`, redact secret-like environment values, and include active resource limits.

## 3. Control Flow, Functions, and Exceptions

- Statements execute in source order. `if`/`elif`/`else`, `while`, `for ... in Range`, `break`, `continue`, and `return` have their standard lexical behavior.
- Functions are called by value. Parameters are bound to new local slots; omitted parameters are `NIL`. Global variables visible to a function follow lexical/visible-global rules implemented by the compiler.
- Calls are guarded by configurable call-depth and stack-headroom checks. Exceeding them raises a catchable `Maximum call stack depth exceeded` runtime error.
- `try/catch/finally` catches both language `throw` values and recoverable runtime faults (division by zero, invalid conversion, stack depth, OOM budget rejection) raised in protected code. `finally` always executes on normal completion, caught exception, or unwinding return, and a pending exception is rethrown after `finally` unless replaced.
- Uncaught exceptions print a diagnostic and exit with a non-zero status. Hardware faults outside protected execution produce a fatal diagnostic rather than silent corruption.

## 4. Asynchrony

- `async function` execution returns an async handle; `await` blocks for the worker result and propagates thrown values or runtime errors.
- Worker heaps are isolated per thread. Values crossing worker boundaries (arguments, results, errors) are deep-cloned into the task shared arena; maps and arrays preserve cycles during cloning.
- Worker joins free shared task blocks. Errors in a worker are cloned back to the waiter and remain catchable.

## 5. Garbage Collection and Rooting

- Every managed allocation belongs to the thread-local `GarbageCollector` and has a 16-byte header containing its exact payload size and mark state.
- Live roots are:
  1. Explicit runtime root handles registered through the `RootHandle` and `RootSet` APIs.
  2. Exact value-slot offsets registered by each active JIT frame descriptor. Every JIT function registers its frame base and allocated slot byte range at prologue and unregisters it at epilogue or exception unwinding; only the first word of each 16-byte slot is inspected.
  3. General-purpose registers captured by the in-image JIT safepoint trampoline and passed to the collector together with the frame map.
- Collection never scans arbitrary native C++ stack memory or stale helper stack frames. Runtime helper calls increment a deferred-collection depth in `JITExecutionGuard`, so allocation inside a helper cannot trigger a collection while unrooted C++ locals are live; collection runs only at explicit JIT safepoints.
- JIT safepoints are emitted before runtime calls and allocation-capable expressions/statements, and before preheader reservations. They collect only when adaptive thresholds, stress mode, or budget-headroom pressure require it, preserving hot-loop throughput for allocation-free loops. Low-budget safepoints force collection before large helpers so unreachable garbage is reclaimed before a single helper allocates a large result.
- Dead temporary stack slots are zeroed at statement boundaries so future frame scans cannot retain unreachable objects in stale temporaries.
- Every runtime helper that keeps GC pointers across an allocation must either root them explicitly with `RootHandle`/`RootSet` or run inside `ScopedGCLock`/`JITExecutionGuard`. While a helper is under `JITExecutionGuard`, automatic collection is deferred, so root handles inside the helper do not register stale stack slots that could survive an exception jump.
- Collection marks transitively through strings (no nested pointers), arrays (live elements or forwarding pointer), maps (occupied keys/values or forwarding pointer), and structs (fields according to field tags).
- An allocation that would exceed the effective memory budget triggers a collection first when collection is permitted, then fails with a catchable out-of-memory error if the live set still cannot fit.
- Stress mode (`NEVAARIZE_STRESS_GC`) collects every few allocations to expose missing roots; passing stress mode is part of the runtime contract verification gate.

## 6. Error and Policy Model

- Invalid source input fails before execution with a non-zero exit code and a diagnostic containing the failing rule.
- Recoverable runtime errors either throw a catchable value or terminate with a non-zero exit code, never returning corrupt data.
- Uncaught runtime errors and thrown values print bounded source-located stack traces with file, line, column, and function names across optimized JIT, no-opt JIT, persistent cached code, the reference evaluator, imported modules, and async worker propagation. Synchronous traces are capped at 16 frames, recursion-overflow diagnostics stay bounded without scanning an exhausted stack, and diagnostics never include secret values or environment contents.
- Resource policy limits are observable and safe: parse depth, memory budget, call depth, JSON depth/size, handle caps, buffer caps, and harness job limits produce deterministic errors.
- Standard library calls reject invalid handles, oversized requests, malformed JSON/CSV, and I/O failures explicitly.

## 7. Verification Obligations

A change is contract-conformant only when the verification gate in `scripts/test.sh verify` passes on Ubuntu 26.04 LTS inside the resource-capped Docker sandbox:

- strict dependency policy and clean C++26 build;
- golden, negative, and torture suites on release, stress-GC, ASan/LSan, and UBSan binaries;
- deterministic differential programs across optimized JIT, no-opt JIT, evaluator oracle, and IR optimizer pipeline;
- adversarial boundary tests covering loop counts around block factors, numeric limits, container growth/aliasing, strings, exception unwinding, strict sequential float accumulation, and recursion depth;
- low-memory failure injection for discarded temporary liveness, helper OOM cleanup, map growth OOM, mmap/address-space failure, plus dependency-free resolver tests for numeric, hosts, UDP DNS (including concurrent async lookups), NXDOMAIN, and HTTP localhost paths;
- realtime smart resource budget tests for cgroup v2/v1, host `MemAvailable`, PSI pressure, env overrides and zero semantics, derived GC/buffer/handle/orchestrator limits, HTTP 503 admission, dynamic shrink/restore, and stale fallback;
- backend gate covering HTTP headers/query, response envelopes, parser rejection cases, limits/timeouts/overload, chunked client/server paths, keep-alive connection reuse, stale connection recovery, strict client response framing, bounded timeouts, graceful signal shutdown, structured JSON logs, Prometheus metrics, and HTTP stats;
- JIT code-buffer, frame-root metadata, safepoint trampoline, and executable-memory invariants plus GC API invariant tests and the allocating-bridge guard audit;
- full example corpus, including stress-GC execution of every runnable example with GC invariant checks, plus ASan/LSan and UBSan execution of every runnable example;
- ThreadSanitizer execution of async concurrency and async torture suites;
- Valgrind memory check of the torture fixture plus the dedicated `./scripts/test.sh examples-valgrind` gate covering the example corpus under memcheck (`examples/concurrentStress.nva` is excluded from Valgrind due to its multi-billion-iteration runtime and remains covered by stress-GC, ASan/LSan, and TSan), and frontend/JIT/JSON fuzzing;
- `--verify-jit` parity on deterministic golden and contract fixtures.

The contract is intentionally bounded by its assumptions. It defines expected behavior for all valid programs within the supported target and policy limits; it does not claim mathematical proof against arbitrary hardware faults, kernel bugs, or compiler miscompilation.
