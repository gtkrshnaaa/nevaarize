# Nevaarize Language Reference

This reference describes the observable Nevaarize language, runtime semantics, imports, standard library, capabilities, and developer tooling on Linux x86-64. For the formal lexical grammar see [grammar-syntax.md](../spec/grammar-syntax.md), and for internal value representation see [type-system.md](../spec/type-system.md).

## Table of Contents

1. [Path Resolution Rules](#1-path-resolution-rules)
2. [Lexical Rules](#2-lexical-rules)
3. [Types and Values](#3-types-and-values)
4. [Operators and Expressions](#4-operators-and-expressions)
5. [Statements and Control Flow](#5-statements-and-control-flow)
6. [Functions and Async](#6-functions-and-async)
7. [Structs](#7-structs)
8. [Exceptions](#8-exceptions)
9. [Modules and Imports](#9-modules-and-imports)
10. [Standard Library](#10-standard-library)
11. [Capabilities and Resource Policy](#11-capabilities-and-resource-policy)
12. [Validation, CLI, and Testing](#12-validation-cli-and-testing)
13. [Complete Example](#13-complete-example)

---

## 1. Path Resolution Rules

Local imports resolve relative to the source directory of the importing file, not relative to the process working directory. Nested imports resolve relative to their own file.

```nva
// File: /project/src/main.nva
import "utils.nva" as utils           // /project/src/utils.nva
import "lib/helper.nva" as helper     // /project/src/lib/helper.nva
import "../config.nva" as config      // /project/config.nva
```

These invocations produce the same resolution:

```bash
cd /project && nevaarize src/main.nva
cd /project/src && nevaarize main.nva
cd / && nevaarize /project/src/main.nva
```

Standard library file helpers (`csv.ParseCSV`, `json.ParseJSON`, `system` files, `http` serve paths where applicable, and other file-path APIs) resolve relative paths against the calling source file directory. The static validator resolves imports recursively and reports errors inside imported files with a path prefix.

## 2. Lexical Rules

### Comments

Single-line comments start with `//` and extend to end of line. Block comments are not part of the language.

```nva
// Single-line comment
print("Hello")  // Inline comment
```

### Identifiers and No-Underscore Policy

Identifiers contain ASCII letters and digits and cannot start with a digit. Underscores are rejected everywhere: variables, functions, parameters, structs, fields, aliases, and loop variables. Use camelCase for variables, functions, parameters, fields, and aliases; use PascalCase for structs.

```nva
myVariable = 10             // accepted
struct UserRecord { id }    // accepted
my_variable = 10            // rejected (No-Underscore Policy)
```

### Keywords

```
function  async  await  return
if  elif  else  for  while  in
break  continue  struct  import  as  stdlib
true  false  and  or
try  catch  throw  finally
```

`function` declares functions. Logical NOT is `!`; `not` is not a keyword. `&&` and `||` are accepted aliases for `and` and `or`.

### String Literals

Strings use double quotes and are limited to one line. Allowed escapes:

```
\n  \t  \r  \\  \"  \'  \0
```

Unknown escapes, raw control characters, raw newlines inside strings, newlines immediately after a backslash, and a trailing backslash at end of file are rejected. Strings are binary-safe and may contain embedded NUL bytes when created with `\0`.

### Numeric Literals

Integers are decimal digits. Floating-point literals require digits after `.` and a complete exponent for `e`/`E` forms.

```nva
0  42  3.14  1e3  2.5E-1     // valid
1.  .5  1e  1e+  12abc       // invalid
```

### Statement Terminators

Statements end at newline, semicolon, or closing brace `}`. Consecutive newlines and semicolons are insignificant separators. `return`, `throw`, and `import` also require a terminator; trailing tokens on the same statement are rejected.

## 3. Types and Values

Nevaarize is dynamically typed with runtime type tags. `type(value)` returns a numeric tag:

| Tag | Type | Description |
|---:|:---|:---|
| `0` | `int` | 64-bit signed integer |
| `1` | `float` | 64-bit IEEE-754 double |
| `2` | `bool` | Boolean (`true` / `false`) |
| `3` | `nil` | Runtime null/absent value produced by APIs; there is no nil keyword literal |
| `4` | `string` | Immutable byte string (UTF-8 text and binary-safe NULs) |
| `5` | `array` | Dynamic heterogeneous array |
| `6` | `map` | Hash map with typed keys |
| `7` | `struct` | User-defined composite record |
| `8` | `function` | Function value tag |
| `9` | `native` | Native standard library function tag |
| `10` | `async` | Async task handle |

### Integers and Floats

- Integers are signed 64-bit values. Division by zero and signed division overflow raise deterministic runtime/arithmetic errors.
- Floats use IEEE-754 double precision. Default accumulation uses strict sequential rounding in optimized JIT, no-opt JIT, and the reference evaluator. `NEVAARIZE_FLOAT_REASSOC=1` opts into loop reassociation for benchmark experiments only.
- Math functions follow IEEE-754 behavior where applicable, including NaN results from operations such as `math.Sqrt(-1.0)`.

### Strings

Strings support instance methods and namespace calls through `stdlib string`. Operations include `trim`, `split`, `join`, `replace`, `substring`, `contains`, `indexOf`, `startsWith`, `endsWith`, `toUpperCase`, `toLowerCase`, `length`/`byteLength`, `isValidUtf8`, UTF-8 code point helpers, and zero-copy view handles.

### Arrays

Arrays are dynamic heterogeneous sequences with indexing, assignment, iteration, `push`, `pop`, `remove`, `size`/`length`/`len`, and numeric aggregate methods (`sum`, `mean`, `max`, `min`, `argmax`, `argmin`, `norm`, `shape`, `dot`, `scale`, `axpy`) on numeric content.

```nva
arr = [1, 2, 3]
arr.push(4)
arr[0] = 10
print(len(arr), arr.size(), arr.length)
```

### Maps

Maps use typed keys. Numeric keys use coercion: `1`, `1.0`, and `true` are the same key; `0`, `-0.0`, and `false` are the same key. Strings compare by exact bytes including NUL. Nil and container keys remain distinct from numeric zero. Common operations: `m[key]`, `m[key] = value`, `m.has(key)`, `m.keys()`, `m.values()`, `m.remove(key)`, `m.size()`, `len(m)`.

```nva
m = {"name": "nevaarize", 1: "one"}
m["version"] = 1
print(m["name"], m.has("version"), len(m))
```

### Built-in Functions

| Function | Description |
|:---|:---|
| `print(args...)` | Print values separated by spaces with trailing newline |
| `write(args...)` | Print values separated by spaces without newline |
| `len(value)` | Byte length for strings; element count for arrays/maps |
| `type(value)` | Numeric runtime type tag |
| `int(value)` | Strict integer conversion (catchable error on invalid input) |
| `float(value)` | Strict double conversion |
| `str(value)` | Deterministic string conversion |
| `Range(start, end)` | Integer array covering `[start, end)` |

## 4. Operators and Expressions

Precedence from highest to lowest:

1. Postfix: `.`, `()`, `[]` (left-to-right)
2. Unary: `-`, `!`, `~` (right-to-left)
3. Multiplicative: `*`, `/`, `%`
4. Additive: `+`, `-`
5. Shift: `<<`, `>>`
6. Relational: `<`, `<=`, `>`, `>=`
7. Equality: `==`, `!=`
8. Bitwise AND: `&`
9. Bitwise XOR: `^`
10. Bitwise OR: `|`
11. Logical AND: `and`, `&&` (short-circuit)
12. Logical OR: `or`, `||` (short-circuit)

Parentheses group expressions. There are no compound assignment operators; write `x = x + 1`.

## 5. Statements and Control Flow

Variables are declared on first assignment. Assignment targets can be identifiers, struct members, or indexed containers.

### If / Elif / Else

Conditions require parentheses:

```nva
if (x > 10) {
    print("Large")
} elif (x > 5) {
    print("Medium")
} else {
    print("Small")
}
```

### While Loop

```nva
while (count < 10) {
    count = count + 1
}
```

### For Loop

`for (variable in iterable)` iterates arrays or `Range(start, end)`:

```nva
for (i in Range(0, 5)) {
    print(i)
}

for (item in items) {
    print(item)
}
```

`break` and `continue` are valid only inside loops and reject trailing tokens. Variables declared inside control blocks remain visible in the enclosing function scope.

## 6. Functions and Async

### Function Declarations

```nva
function add(a, b) {
    return a + b
}

function greet(name) {
    return "Hello, " + name
}
```

- Parameters are comma-separated identifiers in parentheses; duplicate parameter names are rejected.
- Function bodies are braced blocks.
- `return` is valid only inside a function body and may be bare (`return`) or return one expression.
- Functions without an explicit return value produce a runtime `nil` value (tag 3).
- Declared functions are called by name. Source-level closures and passing functions as higher-order callbacks are not supported.

### Recursion

```nva
function factorial(n) {
    if (n <= 1) {
        return 1
    }
    return n * factorial(n - 1)
}
```

Call depth is bounded by runtime stack/call-depth policy and raises a catchable/runtime error instead of overflowing the native stack.

### Async Functions

```nva
async function compute(value) {
    return value * 2
}

task = compute(21)
result = await task
print(result)
```

Calling `async function` dispatches work to the worker thread pool and returns a task handle (type tag `10`). `await` waits for completion, returns the result, and re-throws worker exceptions in the awaiting context. `task.free(task)` releases tasks that are not awaited. Task argument and result cloning preserves cyclic arrays, maps, and structs across thread-local GC arenas.

### Async Stdlib Module

```nva
import stdlib task as a

task = compute(21)
print(a.status(task))   // "pending", "ready", or "invalid"
print(a.isTask(task))
value = a.await(task)
a.free(task)
```

## 7. Structs

Structs declare ordered fields and are instantiated by calling the struct name:

```nva
struct Point {
    x,
    y
}

struct Packed { left; right; }

p = Point(3, 4)
print(p.x, p.y)
p.x = 10
```

Fields are separated by commas, newlines, or semicolons. Same-line whitespace without a separator (`struct Bad { x y }`) is rejected. Duplicate field names are rejected. Structs do not declare methods; write functions that accept struct values.

## 8. Exceptions

```nva
try {
    if (divisor == 0) {
        throw "DivisionByZero"
    }
    result = value / divisor
} catch (err) {
    print("Caught:", err)
} finally {
    cleanup = 1
}
```

- `throw` accepts any value.
- `catch` optionally binds the thrown value to a variable.
- `finally` runs on normal and exceptional exits.
- Uncaught exceptions terminate the script with a non-zero diagnostic.
- Uncaught async worker exceptions propagate when the task is awaited and can be caught with `try / catch`.

## 9. Modules and Imports

### Standard Library Imports

```nva
import stdlib math as m
import stdlib json as j
import stdlib orchestrator as orch
```

Supported module names are validated against the runtime registry of 23 modules. Module/method metadata is validated case-insensitively by `-grammar`; prefer the documented method capitalization.

### Local File Imports

```nva
import "utils/math.nva" as mathUtils
import "../shared/config.nva" as cfg
```

- Paths resolve relative to the importing file's source directory.
- Imported files are parsed and validated recursively.
- Imported functions are callable as `alias.functionName(...)` and unprefixed when no local declaration shadows them.
- Imported structs are available by name.
- Missing imports, circular imports, syntax/lexical errors, and semantic errors in imported files are reported by the validator.
- Direct struct constructor calls through an alias (`alias.StructName(...)`) are not valid; use the struct name.

## 10. Standard Library

All 23 modules are available with `import stdlib <module> as <alias>`. Use `nevaarize docs stdlib` for the module directory and `nevaarize docs module <name>` for detailed references. Full Markdown pages live in `docs/stdlib/`.

| Module | Purpose | Representative Methods |
|:---|:---|:---|
| `ai` | Tensors, models, training, inference | `Zeros`, `Ones`, `Add`, `MatMul`, `Linear`, `ReLU`, `Softmax`, `MSELoss`, `Sequential`, `train`, `predict`, `saveModel`, `loadModel` |
| `task` | Task handles from async functions | `spawn`, `await`, `status`, `isTask`, `free` |
| `buffer` | Mutable byte buffers | `create`, `free`, `clear`, `reserve`, `append`, `appendInt`, `appendChar`, `appendLine`, `length`, `capacity`, `toString` |
| `claw` | HTML parsing and extraction | `CrawlFile`, `CrawlString`, `Select`, `SaveCSV`, `SaveJSON` |
| `codegen` | Polyglot codegen, MVP presets, CRUD, atomic tree, inject, lifecycle (20 languages, 21 methods) | `languages`, `hasLanguage`, `presets`, `module`, `class`, `fn`, `ifElse`, `match`, `loop`, `tryCatch`, `html`, `css`, `project`, `tree`, `remove`, `ephemeral`, `sweep`, `plan`, `rollback`, `inject`, `crud` |
| `crypto` | Secure crypto primitives | `RandomBytes`, `SHA256`, `SHA256Hex`, `SHA512`, `SHA512Hex`, `HMACSHA256`, `HMACSHA256Hex`, `HMACSHA512`, `HMACSHA512Hex`, `PBKDF2HMACSHA256`, `PBKDF2HMACSHA512`, `HKDFSHA256`, `ConstantTimeEqual`, `ChaCha20Poly1305Encrypt`, `ChaCha20Poly1305Decrypt`, `HexEncode`, `HexDecode`, `Base64Encode`, `Base64Decode`, `Base64UrlEncode`, `Base64UrlDecode` |
| `csv` | RFC 4180 CSV | `ParseCSV`, `ParseCSVString`, `WriteCSV`, `WriteFile`, `SaveCSV` |
| `edit` | Atomic surgical file editing, ranges, batch transactions, diffs, directory fsync (18 methods) | `replaceUnique`, `replaceBatch`, `replaceInRange`, `previewReplace`, `findLines`, `diffText` |
| `harness` | JSON transport, capabilities, metrics, workers, durable job store | `readLine`, `writeLine`, `logEvent`, `metricAdd`, `metricRender`, `env`, `setCapabilities`, `capabilities`, `jobOpen`, `sessionOpen`, `runWorker`, `jobStoreInit`, `jobStoreSubmit`, `jobStoreGet`, `jobStoreList`, `jobStoreCancel`, `jobStoreHealth` |
| `http` | HTTP/1.1 server and client | `Server`, `Route`, `Listen`, `ListenAsync`, `Port`, `Stop`, `Stats`, `Response`, `Request`, `Get`, `Post`, `Parse`, `Stringify` |
| `io` | Console and file I/O | `Println`, `Write`, `Input`, `ReadLine`, `ReadFile`, `WriteFile`, `AppendFile`, `WriteFileAtomic`, `FileExists` |
| `json` | Strict JSON parsing, pointers, merge patch, and streaming | `ParseJSON`, `ParseJSONString`, `Stringify`, `IsValid`, `LastError`, `PointerGet`, `MergePatch`, `ScanToken`, `Tokenize`, `StreamCreate`, `StreamFree`, `StreamFeed`, `StreamFinish`, `StreamStatus`, `StreamTokenCount`, `StreamError`, `StreamValue` |
| `math` | Math, trig, rounding, PRNG, constants | `Abs`, `Sqrt`, `Pow`, `Exp`, `Log`, `Log10`, `Floor`, `Ceil`, `Round`, `Sin`, `Cos`, `Tan`, `Asin`, `Acos`, `Atan`, `Atan2`, `Min`, `Max`, `Seed`, `Random`, `RandomInt`, `PI`, `E` |
| `net` | TCP, UDP, Unix sockets | `tcpListen`, `tcpConnect`, `tcpAccept`, `unixListen`, `unixConnect`, `unixAccept`, `send`, `recv`, `close`, `localPort`, `setTimeout`, `udpBind`, `udpSendTo`, `udpRecvFrom` |
| `orchestrator` | Supervised Linux process jobs | `create`, `setCwd`, `setEnv`, `setCapabilities`, `setTimeout`, `setMaxOutputBytes`, `setCancelToken`, `start`, `status`, `wait`, `readStdout`, `readStderr`, `signal`, `cancel`, `close`, `activeCount`, `health` |
| `regex` | Bounded byte-oriented regular expressions with explicit step budgets | `IsValid`, `IsMatch`, `FullMatch`, `Find`, `ReplaceAll` |
| `simd` | Feature detection and vector math | `detect`, `level`, `add`, `sub`, `mul`, `dot`, `sum`, `min`, `max`, `scale`, `sumLoop`, `Vector*` aliases |
| `string` | String transforms, formatting, templates, UTF-8, views | `toUpperCase`, `toLowerCase`, `trim`, `split`, `splitJoin`, `replace`, `substring`, `contains`, `indexOf`, `startsWith`, `endsWith`, `length`, `byteLength`, `join`, `repeat`, `format`, `template`, `charAt`, `charCodeAt`, `codePointCount`, `codePointAt`, `fromCodePoint`, `isValidUtf8`, `viewRoot`, `viewSlice`, `viewLength`, `viewByteAt`, `viewToString`, `viewFree`, `viewActiveCount` |
| `lock` | Locks, wait groups, channels, cancel tokens, atomics | `mutexCreate`, `mutexLock`, `mutexUnlock`, `mutexFree`, `mutexIsLocked`, `rwlockCreate`, `rwlockLockRead`, `rwlockLockWrite`, `rwlockUnlockRead`, `rwlockUnlockWrite`, `rwlockFree`, `rwlockIsLocked`, `waitGroupCreate`, `waitGroupAdd`, `waitGroupDone`, `waitGroupWait`, `waitGroupCount`, `waitGroupFree`, `semCreate`, `semWait`, `semPost`, `semFree`, `channelCreate`, `channelSend`, `channelRecv`, `channelTryRecv`, `channelClose`, `channelFree`, `channelSize`, `cancelCreate`, `cancel`, `isCancelled`, `isset`, `cancelFree`, `atomicCreate`, `atomicAdd`, `atomicGet`, `atomicSet`, `atomicCas` |
| `system` | Files, paths, env, args, CLI parsing, processes | `fileOpen`, `fileRead`, `fileWrite`, `fileSeek`, `fileClose`, `fileFlush`, `fileSize`, `fileExists`, `exists`, `isDir`, `isFile`, `listDir`, `mkdir`, `mkdirAll`, `remove`, `removeAll`, `rename`, `copy`, `move`, `tempDir`, `tempFile`, `readLines`, `writeAtomic`, `walk`, `glob`, `join`, `dirname`, `basename`, `ext`, `normalize`, `abs`, `cwd`, `chdir`, `args`, `argv`, `parseArgs`, `env`, `getEnv`, `setEnv`, `pid`, `waitSignal`, `runProcess`, `capture`, `exit` |
| `baremetal` | Linux x86-64 VM, raw regions, CPU, kernel events, zero-copy I/O | `mmap`, `munmap`, `mprotect`, `madvise`, `memfdCreate`, `regionSize`, `zeroRegion`, `fillRegion`, `copyRegion`, `writeBytes`, `readBytes`, `readByte`, `writeByte`, `readI32`, `writeI32`, `readU32`, `writeU32`, `readU64`, `writeU64`, `readI64`, `writeI64`, `readF32`, `writeF32`, `readF64`, `writeF64`, `pageSize`, `cpuCount`, `cpuCacheLine`, `numaNodes`, `getAffinity`, `setAffinity`, `yieldCpu`, `monotonicNs`, `monotonicRawNs`, `realtimeNs`, `sleepNs`, `getRlimit`, `setRlimit`, `lastErrno`, `errnoName`, `eventfd`, `eventfdWrite`, `eventfdRead`, `timerfd`, `timerfdDrain`, `signalfd`, `epollCreate`, `epollCtl`, `epollWait`, `pipePair`, `writeFd`, `readFd`, `sendfile`, `splice`, `ftruncateFd`, `lseekFd`, `closeFd`, `activeRegions`, `activeFds` |
| `time` | Monotonic clocks, timestamps, sleep, ISO-8601 | `nanos`/`nano`, `micros`, `millis`, `timestamp`, `clock`, `sleep`, `format`, `parseIso8601`, `formatIso8601`, `year`, `month`, `day`, `hour`, `minute`, `second` |
| `websocket` | RFC 6455 WebSocket client and server | `client`, `connect`, `listen`, `accept`, `send`, `sendBinary`, `recv`, `ping`, `close`, `closeHandle`, `lastOpcode`, `lastError` |

## 11. Capabilities and Resource Policy

`harness.setCapabilities(mask)` controls native capability bits monotonically:

| Bit | Value | Capability |
|---:|---:|:---|
| 1 | `1` | Filesystem read |
| 2 | `2` | Filesystem write |
| 4 | `4` | Network |
| 8 | `8` | Environment |

The startup mask is `15` unless `NEVAARIZE_CAPABILITY_MASK` sets a lower ceiling. `setCapabilities` can only clear bits and returns the effective mask; dropped capabilities cannot be re-enabled by script code. `orchestrator.setCapabilities(handle, mask)` assigns a per-job child mask intersected with the parent mask. Worker children receive the effective mask through `NEVAARIZE_CAPABILITY_MASK`, scrubbed environment variables, `PR_SET_NO_NEW_PRIVS`, disabled dumpability, `umask 077`, zero core dumps, bounded rlimits, and closed extra descriptors. Denied operations fail closed with documented return values.

Common environment limits include `NEVAARIZE_MAX_MEMORY_BYTES`, `NEVAARIZE_MAX_PARSE_DEPTH`, `NEVAARIZE_MAX_CALL_DEPTH`, `NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH`, `NEVAARIZE_MAX_HANDLES`, `NEVAARIZE_MAX_ASYNC_QUEUE`, `NEVAARIZE_JSON_MAX_BYTES`, `NEVAARIZE_JSON_MAX_DEPTH`, `NEVAARIZE_BUFFER_MAX_BYTES`, `NEVAARIZE_BUFFER_MAX_TOTAL_BYTES`, `NEVAARIZE_HARNESS_MAX_LINE_BYTES`, `NEVAARIZE_HARNESS_MAX_JOBS`, `NEVAARIZE_ORCHESTRATOR_*`, `NEVAARIZE_WORKER_MEMORY_BYTES`, `NEVAARIZE_WORKER_NOFILE`, `NEVAARIZE_WORKER_FSIZE_BYTES`, `NEVAARIZE_WORKER_MAX_PROCESSES`, `NEVAARIZE_HTTP_*`, `NEVAARIZE_LOG_LEVEL`, and `NEVAARIZE_FLOAT_REASSOC`. Run `nevaarize docs environment` or read [stdlib README](../stdlib/README.md#resource-policy) for defaults and semantics.

## 12. Validation, CLI, and Testing

Static validation without execution:

```bash
./bin/nevaarize -grammar file.nva
./bin/nevaarize -grammar directory/
```

The validator checks lexical rules, syntax, naming, duplicate declarations, unknown stdlib modules/methods/members, undefined functions/variables, recursive local imports, and imported-file diagnostics.

Execution modes:

```bash
./bin/nevaarize file.nva               # optimized native JIT
./bin/nevaarize --jit-no-opt file.nva  # unoptimized JIT baseline
./bin/nevaarize --eval-oracle file.nva # native C++26 reference evaluator
./bin/nevaarize --ir-opt file.nva      # AST -> IR -> optimizer path
./bin/nevaarize --verify-jit file.nva  # compare all three modes
```

Documentation and tests:

```bash
./bin/nevaarize docs
./bin/nevaarize docs list
./bin/nevaarize docs module orchestrator
./bin/nevaarize guide troubleshooting
./scripts/test.sh docs
./scripts/test.sh validator
./scripts/test.sh orchestrator
./scripts/test.sh verify
```

All builds and tests run inside the resource-capped Docker sandbox via `./scripts/test.sh`.

## 13. Complete Example

```nva
import stdlib task as a
import stdlib math as m
import stdlib time as t

struct Task {
    name,
    priority
}

function score(task) {
    return task.priority * m.Abs(task.priority)
}

async function processTask(task) {
    return task.name + ":" + str(score(task))
}

tasks = [Task("Deploy", 5), Task("Docs", 2), Task("Review", 4)]
start = t.nanos()

for (task in tasks) {
    if (task.priority >= 3) {
        print(task.name, score(task))
    }
}

result = await processTask(tasks[0])
elapsedNs = t.nanos() - start
print("result:", result, "elapsedNs:", elapsedNs)

pending = processTask(tasks[1])
a.free(pending)
```

## Optional Static Typed Mode (G005)

Nevaarize supports additive, opt-in lowercase type annotations in dedicated type positions without adding keywords or altering dynamic programs:

- **Scalar & dynamic types**: `int`, `float`, `bool`, `string`, `any`
- **Generic built-ins**: `array<T>`, `map<K, V>`, `task<T>` (nested `>>` splitting supported)
- **Struct & function types**: `PascalCase` struct names and `(T1, T2) -> R`

```nva
struct Point {
    x: float,
    y: float
}

function dot(a: Point, b: Point): float {
    return a.x * b.x + a.y * b.y
}

function acceptAny(raw: any): int {
    checked: int = raw
    return checked + 1
}

grid: array<array<int>> = [[1, 2], [3, 4]]
emptyNums: array<int> = []
scores: map<string, int> = {"alice": 92}
p: Point = Point(3.0, 4.0)
print(dot(p, p), grid[1][0], len(emptyNums), scores["alice"], acceptAny(41))
```

Rules:
- Dynamic mode remains the default when no annotation is present.
- Adding any annotation to a function requires all parameters to carry types (use `any` for dynamic holes). Return types may be annotated or inferred when all return paths agree.
- Adding any annotation to a struct requires all fields to carry types.
- Empty collection literals (`[]` and `{}`) require annotation context.
- Type checking runs consistently across `-grammar`, CLI execution, and `nevaarize lsp`.
- Checked runtime boundaries (`any -> T`) fail closed with catchable exceptions identically across optimized JIT, no-opt JIT, and `--eval-oracle`.
- See `examples/typed/` for 13 verified programs covering G005 and G006 (scalars, structs, nested collections, algorithms, async tasks, stdlib, JSON/crypto, exceptions, matrices, `void`/`nil`/`T?`, `result<T, E>`, sized primitives, tuples, and tagged enums).

## Expanded Static Type System (G006)

G006 extends the opt-in static typed layer while preserving 100% compatibility with dynamic code:

- **`void`, `nil`, and nullable `T?`**: functions without values declare `: void`; nullable bindings/returns (`string?`) require explicit `!= nil` narrowing before assigning to non-null `T`.
- **`result<T, E>`**: construct with `ok(value)` or `err(error)`; inspect with `.isOk()`, `.value()`, and `.error()`.
- **Sized numeric primitives**: `i32`, `u32`, `u64`, `f32`, and `byte` with compile-time literal range checking and unboxed integer JIT fast-path propagation.
- **Tuples and destructuring**: declare `(T1, T2)` return/binding types and unpack with `q, r = divMod(17, 5)`.
- **Tagged `enum`**: declare `enum JobState { queued, running(workerId: int), failed(reason: string), done(exitCode: int) }` with type-checked constructors and payload validation.
