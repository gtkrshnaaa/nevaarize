<p align="center">
  <img src="docs/assets/img/nvatextlogo.svg" alt="NEVAARIZE" width="900">
</p>

---

**Nevaarize** is a high-performance programming language with a **native JIT compiler** that generates Linux x86-64 machine code at runtime. Features include **async/await** concurrency, an integrated **mark-sweep garbage collector** with conservative stack scanning and configurable resource budgets, and a modular standard library. Built entirely in C++26 with zero external dependencies.

> **⚠️ Early Development:** Nevaarize is under active development. Only scripts inside the `examples/` directory have been verified to run correctly. Scripts outside the provided examples may encounter unexpected behavior or unsupported edge cases. Features described here reflect the language's current capabilities as demonstrated by the example programs.

---

## A Taste of Nevaarize

This single example demonstrates most of the language's features — structs, functions, arrays, control flow, stdlib imports, and async/await:

```nva
import stdlib time as t

// Struct definition
struct Task {
    name,
    priority
}

// Function with logic
function filterHighPriority(tasks) {
    result = []
    for (task in tasks) {
        if (task.priority >= 3) {
            result.push(task.name)
        }
    }
    return result
}

// Async computation
async function processQueue(tasks) {
    high = filterHighPriority(tasks)
    print("High priority tasks:", len(high))
    for (name in high) {
        print(" -", name)
    }
    return len(high)
}

// Main flow
tasks = [
    Task("Deploy", 5),
    Task("Review", 3),
    Task("Coffee", 1),
    Task("Hotfix", 4)
]

start = t.clock()
count = await processQueue(tasks)
elapsed = t.clock() - start

print("Processed", count, "tasks in", elapsed, "seconds")
```

---

## Performance Highlights

> Benchmarks executed on: **Intel i5-1135G7 @ 2.40GHz | Ubuntu 24.04.4 LTS | 8GB RAM**
> Performance numbers are indicative and vary by hardware. See [`languagebench/battle_report.txt`](languagebench/battle_report.txt) for full results.

| Category | Performance | vs Rust | vs Zig | vs Node.js |
|----------|------------|---------|--------|------------|
| **Integer Add** | **4117M ops/sec** | **1.05x faster** | **1.01x faster** | **3.2x faster** |
| **Double Arith** | **2077M ops/sec** | **1.99x faster** | **1.99x faster** | **2.0x faster** |
| **Array Push** | **3742M ops/sec** | **12.7x faster** | **10.8x faster** | **65x faster** |
| **Memory Usage** | **4.82 MB** | **53% less** | **38% less** | **21x less** |

### Comparison Table

| Languages | Integer Add | Double Arith | String Concat | Array Push | Struct Access | Peak RAM |
|-----------|-------------|--------------|---------------|------------|---------------|----------|
| **Nevaarize** | **4,117M** | **2,077M** | 474M | **3,742M** | 1,457M | **4.82MB** |
| Zig (ReleaseFast) | 4,044M | 1,041M | 1,413M | 344M | **4,053M** | 7.8MB |
| Rust (LLVM -O) | 3,904M | 1,042M | 993M | 294M | 3,816M | 10.4MB |
| Go 1.21 | 3,870M | **3,762M** | 0.03M | 88M | 3,766M | 46.3MB |
| Node.js (V8) | 1,257M | 1,017M | 15M | 57M | 1,119M | 102MB |
| PHP 8 JIT | 3,266M | 1,019M | 110M | 81M | 421M | 48.8MB |
| Java 21 | 3,725M | 518M | 0.06M | 56M | 990M | 626MB |
| LuaJIT | 1,026M | 966M | 0.01M | 243M | 1,043M | 14.3MB |
| PHP 8 Std | 463M | 247M | 75M | 62M | 101M | 45.4MB |
| Lua 5.4 | 208M | 146M | 0.04M | 65M | 98M | 21.6MB |
| Python 3 | 49M | 34M | 24M | 28M | 34M | 49.6MB |

> See full results in [`languagebench/battle_report.txt`](languagebench/battle_report.txt)

---

## Quick Start

### Prerequisites

- **C++26 Compiler**: Clang 18+ (default) or GCC 14+ supporting `-std=c++26`
- **Linux x86-64 CPU**: x86-64-v2 baseline required (SSE4.2 and POPCNT); SIMD helpers use scalar-safe baseline code unless built for a higher target
- **Linux**: Primary supported platform
- **Build tooling**: `make` and Python 3 for the strict dependency policy guard; Python is not a runtime dependency
- **Runtime dependencies**: None; the binary links only the system C/C++ runtime libraries

### Strict Zero-External-Dependency Policy

Only the C++26 standard library, compiler intrinsic headers, and allowlisted Linux/POSIX interfaces are permitted. External headers, `-l` link flags, dynamic loading APIs, vendored directories, package manifests, prebuilt archives, and third-party build systems are rejected before compilation by the Makefile policy gate and after linking by the binary linkage audit. The complete allowlist and enforcement contract live in [`docs/internals/dependency-policy.md`](docs/internals/dependency-policy.md).

### Build & Run

```bash
git clone https://github.com/gtkrshnaaa/nevaarize.git
cd nevaarize
make

# Run an example natively
./bin/nevaarize examples/basics.nva
```

### Mandatory Execution Policy: Isolated Docker Sandbox

To protect developer workstation stability from memory exhaustion, swap thrashing, or thermal shutdowns during language and algorithm development, **all test runs and script verifications must execute inside the Docker sandbox**. Unverified JIT scripts, custom allocators, and complex dynamic structures can trigger unbounded memory growth. Running in the isolated sandbox guarantees that runaway memory usage is intercepted cleanly by container cgroups (exit code 137: OOMKilled) without impacting host OS responsiveness.

The sandbox runner (`scripts/test.sh`) automatically probes host capacity and enforces a hard resource ceiling:
- **CPU Core Cap**: 50% of physical host CPU cores (`nproc / 2`).
- **RAM Cap**: 50% of physical host memory.
- **Swap Thrash Guard**: Swap limit equals physical memory limit (prevents disk thrashing).

#### Standard Verification Commands

```bash
# Run any script inside the isolated container sandbox
./scripts/test.sh run examples/basics.nva

# Run with AddressSanitizer and LeakSanitizer for memory safety
./scripts/test.sh asan examples/basics.nva

# Run Valgrind memcheck for byte-level heap and pointer diagnostics
./scripts/test.sh valgrind examples/basics.nva

# Clean build and run regression smoke suite inside sandbox
./scripts/test.sh all

# Compile release binary safely inside container
./scripts/test.sh build

# Clean baseline release build, ThreadSanitizer build and check
./scripts/test.sh clean-build
./scripts/test.sh build-tsan
./scripts/test.sh tsan tests/golden/07_async_concurrency.nva

# Run the strict C++ stdlib-only dependency policy guard
./scripts/test.sh deps-check

# Run the computational adequacy suite (weighted 100/100 gate)
./scripts/test.sh adequacy
```

#### Alternative Docker Compose Invocations

You can also run tests directly with Docker Compose:

```bash
# Interactive shell inside test container
docker compose run --rm test

# Execute a specific script via Docker Compose
docker compose run --rm test bash -c "./bin/nevaarize examples/basics.nva"

# Valgrind memory inspection service
docker compose run --rm valgrind
```

---

## Examples

Nevaarize ships with **64 verified example programs**. See `examples/verification_report.txt` for full test results.

| Directory | Count | Description |
|-----------|-------|-------------|
| `algorithm/` | 15 | Sorting, searching, math, geometry, DP |
| `richcodesample/` | 27 | Game of Life, neural network, crypto, sudoku solver, etc. |
| `modules/` | 6 | Multi-file module import system |
| `benchmarks/` | 1 | Full benchmark suite |
| `stdlibtest/` | 3 | CSV, JSON, String stdlib tests |
| *(standalone)* | 8 | Basics, async, GC, maps, exceptions, etc. |

```bash
# Run the full example suite
bash examples/runExamples.sh
```

---

## Architecture

```
Source Code (.nva)
       ↓
   [Lexer]     → Token stream
       ↓
   [Parser]    → Abstract Syntax Tree
       ↓
   [JIT]       → Linux x86-64 machine code
       ↓
   [Execute]   → Direct CPU execution
```

**Key internals:**
- **Direct code generation**: no interpreter and pure machine code
- **Type specialization**: runtime type-based optimization
- **Mark-sweep GC**: conservative full-stack root scanning, 64-bit object headers, configurable memory budget, and cycle-safe async cloning
- **Async/Await**: pooled task-based concurrency with cross-thread exception propagation and explicit task release
- **Complete system surface**: binary-safe file handles, filesystem operations, TCP/UDP/Unix sockets, subprocesses, synchronization primitives, and chunked HTTP
- **Zero dependencies**: no LLVM, no third-party libraries, only the C++26 standard library and Linux POSIX interfaces

---

## Standard Library

| Module | Import | Functions |
|--------|--------|-----------|
| **Math** | `import stdlib math as m` | `m.Sqrt()`, `m.Pow()`, `m.Sin()`, `m.Abs()`, etc. |
| **Time** | `import stdlib time as t` | `t.clock()`, `t.nanos()`, `t.sleep()`, `t.format()` |
| **IO** | `import stdlib io as io` | Binary-safe file read/write/append, terminal I/O |
| **AI** | `import stdlib ai as ai` | Tensor ops, layers, optimizers, model persistence with shape validation |
| **JSON** | `import stdlib json as j` | Strict parse, deterministic stringify, validation, token/stream scan |
| **CSV** | `import stdlib csv as csv` | RFC 4180 parsing including multiline quoted fields |
| **String** | `import stdlib string as s` | Instance methods, split/join/replace, UTF-8 validation, code points, zero-copy views |
| **Buffer** | `import stdlib buffer as b` | Mutable builders with reserved capacity and deterministic release |
| **Harness** | `import stdlib harness as h` | Headless JSON line transport, capability sandbox, jobs, sessions, worker isolation |
| **System** | `import stdlib system as sys` | Binary file handles, filesystem ops, argv/env, subprocess pipelines, explicit exit |
| **Net** | `import stdlib net as net` | TCP, UDP, and Unix stream sockets with capability gates |
| **Sync** | `import stdlib sync as syn` | Mutexes, semaphores, channels, cancellation tokens, atomics |

Resource budgets such as `NEVAARIZE_MAX_MEMORY_BYTES`, `NEVAARIZE_MAX_PARSE_DEPTH`, `NEVAARIZE_JSON_MAX_DEPTH`, `NEVAARIZE_BUFFER_MAX_BYTES`, and `NEVAARIZE_HTTP_MAX_BODY_BYTES` are configurable; see [stdlib reference](docs/stdlib/README.md#resource-policy). Capability bits in `harness.setCapabilities(mask)` gate filesystem reads (`1`), filesystem writes (`2`), network access (`4`), and environment access (`8`) across every native runtime entry point, and worker children inherit the parent mask.

---

## Code Style

Nevaarize enforces a **No-Underscore Policy** — use `camelCase`:

```nva
myVariable = 10              // OK
function calculateSum(a, b) {}   // OK

my_variable = 10             // Rejected
function calculate_sum(a, b) {}  // Rejected
```

---

## Documentation

- **[Installation Guide](https://gtkrshnaaa.github.io/nevaarize/pages/installation.html)**
- **[Quick Start](https://gtkrshnaaa.github.io/nevaarize/pages/quickstart.html)**
- **[Language Reference](https://gtkrshnaaa.github.io/nevaarize/pages/basics.html)**
- **[Examples](https://gtkrshnaaa.github.io/nevaarize/pages/examples.html)**

---

## License

MIT License — See [LICENSE](LICENSE) for details.

---

<p align="center">
  <strong>Nevaarize</strong> — Native JIT Performance, Zero Compromise
</p>
