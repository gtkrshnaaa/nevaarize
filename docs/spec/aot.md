# Nevaarize True AOT ELF64 Compiler (`nevaarize build`)

Nevaarize compiles `.nva` programs directly into **standalone, zero-engine static Linux x86-64 `ET_EXEC` ELF64 binaries** without requiring `gcc`, `clang`, `ld`, `as`, or libc on the build or target machine.

## CLI Usage

```bash
# Compile a program to a standalone static Linux x86-64 ELF64 binary
nevaarize build app.nva -o app

# Alias flag
nevaarize build app.nva -to app

# Machine-readable JSON diagnostics (for editors and AI agents)
nevaarize build app.nva -o app --json-diagnostics
```

Generated binaries are written atomically with mode `0755` and contain:
- **Zero Nevaarize engine** (no lexer, parser, JIT compiler, or GC runtime bundled).
- **Zero dynamic library dependencies** (`PT_LOAD` RX code + RO data, plus a 16 KB zero-initialized RW BSS segment at `0x600000`).
- **Direct Linux x86-64 syscalls** (`SYS_read`, `SYS_write`, `SYS_openat`, `SYS_close`, `SYS_unlink`, `SYS_mmap`, `SYS_munmap`, `SYS_pipe2`, `SYS_fork`, `SYS_dup2`, `SYS_execve`, `SYS_wait4`, `SYS_socket`, `SYS_setsockopt`, `SYS_bind`, `SYS_listen`, `SYS_accept`, `SYS_getsockname`, `SYS_clock_gettime`, `SYS_nanosleep`, `SYS_getrandom`, `SYS_epoll_*`, `SYS_eventfd2`, `SYS_sched_getaffinity`, `SYS_clone`, `SYS_futex`, `SYS_io_uring_setup`, `SYS_exit`).

## Diagnostics

Compile-time diagnostics classify errors cleanly into:
- User errors (syntax, arity, division by zero, `error[aot.unsupported]`) with source snippets and help hints.
- Internal compiler errors (ICE) with diagnostic context for engine maintainers.
- JSON output via `--json-diagnostics`.

Unsupported constructs fail closed with `error[aot.unsupported]` rather than silently bundling the JIT runtime.

## Supported Language & Stdlib Coverage

Across the `1,748`-file `examples/` corpus, true AOT compiles **`1,748 / 1,748` (100%)** with `FAIL_CLOSED=0` and `ICE=0` (including `120/120` under `examples/pointers/`), verified by `tests/aot/runAotTests.nva` (`64/64` AOT-vs-JIT parity checks).

### Core Language
- Unboxed `int` (64-bit, decimal and `0x...`/`0X...` hexadecimal literals), SSE2 `float` (`f64`), `bool`, `void`, `nil`, `string` (`"..."`, `'...'`, `"""..."""`, `'''...'''`, raw `r`-strings, and `f`-strings), `array` (including 2D element kind tracking, slicing, negative indexing), `map` (including map literal value element kinds, `m.get(key, default)`, `in`/`not in`), `struct` (with per-struct field offsets/kinds and return-type tracking), `tuple`, tagged `enum`, `result<T, E>`, `T?`.
- High-velocity ergonomics (G018): compound assignment (`+=`, `-=`, `*=`, `/=`, `%=`), ternary (`cond ? a : b`), chained comparisons (`a < b < c`), default parameter values (zero-overhead AST expansion), array/map destructuring (`[a, b] = arr`, `{k, v} = m`).
- Opt-in smart hybrid pointers (`*T`), scoped borrows (`&T`, `&x`), dereference/mutation (`*p`, `*p = val`), GC-bypassing freelist slab, auto-free on return/scope exit, and auto-deref on `*Struct`/`call().field`.
- Control flow: `if`/`elif`/`else`, `while`, `for (x in ...)`, `Range(a, b)`, `break`, `continue`, `return`.
- Functions with System V AMD64 register ABI (up to 6 params) + stack ABI (`>6` params), recursion, module globals in RW BSS (no local shadowing on mutation), and compile-time recursive `IMPORT_FILE` inlining.
- `try`/`catch`/`finally`/`throw` via RW BSS exception frame stack (`0x601000`), including inner `finally` execution on rethrow inside `catch`.
- Synchronous `async`/`await` lowering (plus low-level `SYS_clone` + `SYS_futex` primitives).

### Freestanding Standard Library Highlights (21/23 Modules Lowered; `edit` and `codegen` are JIT/Evaluator)
- **`math`**: SSE2/SSE4.1/x87 math including `Sqrt`, `Abs`, `Floor`, `Ceil`, `Round`, `Pow`, `Cbrt`, `Hypot`, `IsNaN`, `IsInf`, `IsFinite`, `Gamma`, `Det`, `Solve`, `Dot`, `Integrate`, `Root`, `Fft`/`Ifft`, `Sum`, `Mean`, `StdDev`, `Gcd`, `IsPrime`, `Popcnt`, `Random`/`RandomInt` (`SYS_getrandom`).
- **`string`**: `substring`, `indexOf`, `contains`, `startsWith`, `endsWith`, `toUpperCase`, `toLowerCase`, `trim`, `replace`, `split`, `template`, `format`, `charCodeAt`.
- **`time`**: `SYS_clock_gettime`, `SYS_nanosleep`, UTC `format`.
- **`system`**: `join`, `dirname`, `basename`, `ext`, `normalize`, `tempDir`, `tempFile`, `writeAtomic`, `readLines`, `remove`, `parseArgs`, `capture` (`pipe2`/`fork`/`execve`/`wait4`), `exit`.
- **`baremetal`**: `mmap`, `munmap`, `mprotect`, `mmapExec`, `protectRx`, `protectRw`, `munmapExec`, `callFn0`..`callFn4` (W^X guarded 24B descriptor `{addr, len, prot}`), `zeroRegion`, `writeBytes`/`readBytes`, `pageSize`, `cpuCount`, `numaNodes`, `monotonicNs`, typed raw memory access, `eventfd`, `epoll*`, `closeFd`, plus AOT-only **`arenaMark()`**, **`arenaReset(mark)`**, **`ioUringSetup(entries)`**, **`ioUringSupported()`**.
- **`simd`**: `cpuid` detection (`level`, `detect`) and SSE2 vector ops.
- **`csv`**: RFC 4180 quote-aware `ParseCSV` and `ParseCSVString`.
- **`json`**: recursive-descent `ParseJSON` / `ParseJSONString` (with `.frac`/`e+-exp` handling), `Stringify` (`map`, `array`, `string`, `bool`, `float`, `int`), `IsValid`, and `LastError`.
- **`crypto`**: FIPS 180-4 `SHA256Hex` (exact parity with JIT).
- **`ai`**: SSE2 tensor ops (`Zeros`, `Full`, `RandU` via `SYS_getrandom`, `Add`, `Sub`, `Scale`, `Mean`, `MSELoss`, `L1Loss`, `ReLU`, `LeakyReLU`, `GELU`, `SiLU`, `Softmax`, `OneHot`, `.max()`, `.min()`, `.argmax()`, `.argmin()`).
- **`harness`**: real `SYS_read`/`SYS_write` line I/O, BSS counters, `_start` `envp` lookup (`env`), metrics + Prometheus `metricRender`, structured JSON `logEvent`, and `AF_UNIX` `listenUnix`/`acceptUnix`/`closeUnix`.
- **`http`**: real `AF_INET` loopback `ListenAsync`/`Stop` (`getsockname`), `Response`/`Stats`, `parseRequest`, `Route` compiled function-pointer registration, and `dispatch`.
- **`claw`**: HTML element parser (`CrawlFile` with inner text extraction into `el["text"]`), tag `Select`, and `SaveCSV`/`SaveJSON`.

## Runtime Parity Notes (AOT vs JIT)

The following deeper stacks are complete in `nevaarize` JIT and remain minimal or planned for future AOT expansion:
- Full TLS 1.3 handshake/record engine (`ChaCha20-Poly1305` / `AES-128-GCM`), HTTP/2 (`h2`) HPACK multiplexing, and WebSocket framing inside emitted AOT binaries.
- Full neural network backpropagation & binary `.nmod` model format in AOT `ai`.
- Full CSS descendant selector engine (e.g. `div.card h2.card-title`) in AOT `claw`.
- Preemptive multi-worker `async`/`await` scheduling (AOT lowers `async`/`await` synchronously while exposing `SYS_clone` + `SYS_futex` building blocks).

## Terminal Documentation

```bash
nevaarize docs aot
nevaarize docs aot --json
```
