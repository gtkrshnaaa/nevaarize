# Nevaarize Runtime Contract

This document freezes the observable semantics of valid Nevaarize programs on the supported execution target. It is the reference contract for the native JIT, the unoptimized JIT mode, and the C++ reference evaluator. Syntax, keywords, and program surface are unchanged by this contract.

## 1. Supported Target

- Operating system: Linux on x86-64.
- Compiler baseline: x86-64-v2 (SSE4.2, POPCNT, CMPXCHG16B).
- Execution environment: a process permitted to map writable memory and switch it to executable memory, with normal Linux process, file, network, and thread syscalls available.
- Standalone release builds are statically linked against the system runtime. Hostname resolution through `getaddrinfo` and `gethostbyname` depends on matching glibc NSS modules when static linking is used; applications that require a specific resolver configuration should use an environment that provides matching NSS modules or restrict themselves to IP literals.
- Resource availability is bounded by the effective memory budget (`NEVAARIZE_MAX_MEMORY_BYTES`, otherwise the cgroup limit when present), stack bounds, process file descriptor limits, and kernel limits. Exceeding a budget produces a deterministic Nevaarize error rather than silent corruption.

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
- Floating-point addition is associative only in the mathematical sense, not in IEEE-754 arithmetic. For a recognized pure additive accumulator loop (`acc = acc + constant`), the optimizing JIT is explicitly permitted to reassociate additions across loop iterations using packed or independent accumulators. This is a defined optimization latitude, not undefined behavior. Programs that require bit-exact sequential rounding must not rely on reassociation; use the `--jit-no-opt` mode or the reference evaluator when bit-exact sequential evaluation is required.
- All other scalar floating expression evaluation follows the left-to-right order of the AST.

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
- JIT safepoints are emitted before runtime calls and allocation-capable expressions/statements, and before preheader reservations. They collect only when adaptive thresholds or stress mode require it, preserving hot-loop throughput for allocation-free loops.
- Every runtime helper that keeps GC pointers across an allocation must either root them explicitly with `RootHandle`/`RootSet` or run inside `ScopedGCLock`/`JITExecutionGuard`.
- Collection marks transitively through strings (no nested pointers), arrays (live elements or forwarding pointer), maps (occupied keys/values or forwarding pointer), and structs (fields according to field tags).
- An allocation that would exceed the effective memory budget triggers a collection first when collection is permitted, then fails with a catchable out-of-memory error if the live set still cannot fit.
- Stress mode (`NEVAARIZE_STRESS_GC`) collects every few allocations to expose missing roots; passing stress mode is part of the runtime contract verification gate.

## 6. Error and Policy Model

- Invalid source input fails before execution with a non-zero exit code and a diagnostic containing the failing rule.
- Recoverable runtime errors either throw a catchable value or terminate with a non-zero exit code, never returning corrupt data.
- Resource policy limits are observable and safe: parse depth, memory budget, call depth, JSON depth/size, handle caps, buffer caps, and harness job limits produce deterministic errors.
- Standard library calls reject invalid handles, oversized requests, malformed JSON/CSV, and I/O failures explicitly.

## 7. Verification Obligations

A change is contract-conformant only when the verification gate in `scripts/test.sh verify` passes on Ubuntu 26.04 LTS inside the resource-capped Docker sandbox:

- strict dependency policy and clean C++26 build;
- golden, negative, and torture suites on release, stress-GC, ASan/LSan, and UBSan binaries;
- deterministic differential programs across optimized JIT, no-opt JIT, evaluator oracle, and IR optimizer pipeline;
- adversarial boundary tests covering loop counts around block factors, numeric limits, container growth/aliasing, strings, exception unwinding, and recursion depth;
- JIT code-buffer and executable-memory invariants plus GC API invariant tests;
- full example corpus, including stress-GC execution of every runnable example with GC invariant checks, plus ASan/LSan and UBSan execution of every runnable example;
- ThreadSanitizer execution of async concurrency and async torture suites;
- Valgrind memory check and frontend/JIT/JSON fuzzing;
- `--verify-jit` parity on deterministic golden and contract fixtures.

The contract is intentionally bounded by its assumptions. It defines expected behavior for all valid programs within the supported target and policy limits; it does not claim mathematical proof against arbitrary hardware faults, kernel bugs, or compiler miscompilation.
