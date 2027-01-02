<p align="center">
  <img src="docs/assets/img/nvatextlogo.svg" alt="NEVAARIZE" width="900">
</p>

---

**Nevaarize** is a high-performance programming language with both a **native JIT compiler** and a **freestanding zero-engine static ELF64 AOT compiler** (`nevaarize build`) targeting Linux x86-64. It combines **async/await** concurrency, a **mark-sweep garbage collector** with precise root maps and configurable resource budgets, opt-in **smart hybrid pointers & borrows** (`*T`, `&T`, `&x`, `*p`), a native **standard library** with 23 modules, and strict static validation. The compiler, runtime, and standard library are built entirely in C++26 with **zero external dependencies**.

The project targets **Linux x86-64-v2 and newer** with a static release binary (`v0.11.1`). The current verification baseline covers golden, negative, and torture suites across sanitizers, a syntax validator suite, an orchestrator process-supervision suite, engine stability clusters, differential execution, backend hardening, fuzzing, **64/64 true AOT-vs-JIT parity tests**, and **1,748 verified example programs** (`TRUE_AOT_OK=1748 FAIL_CLOSED=0 ICE=0`, including **120** smart hybrid pointer & `baremetal` W^X examples under `examples/pointers/`). See the [runtime contract](docs/internals/runtime-contract.md), [engine stability contract](docs/internals/stability-contract.md), [verification status](docs/internals/testing-and-hardening-plan.md), and [production backend guide](docs/internals/backend-guide.md).

> **Absolute development principles:** Every contributor and automated agent must read and obey [Nevaarize Absolute Development Principles](docs/internals/development-principles.md). These rules are absolute and must never be violated. They fix the target to Linux x86-64, freeze syntax and grammar, require first-place speed and lowest resource use, forbid external dependencies, and require the current C++ standard. Only [@gtkrshnaaa](https://github.com/gtkrshnaaa) may change that document, through a direct manual edit to the file.

---

## Quick Install

Install Nevaarize on Linux x86-64 with one command:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash
```

The installer downloads the `main` source archive, builds the static release binary with the strict dependency guard enabled, verifies the installed binary, and places it in `$HOME/.local/bin/nevaarize`. It shows a clean minimal header and progress bar while keeping compiler output hidden on success. Use `-fsSL` with a single `f`.

For prerequisites, installer options, PATH setup, custom installations, manual builds, uninstall steps, and troubleshooting, read the full [Installation Guide](docs/INSTALLATION.md).

---

## Product Harness

The repository includes a production-shaped reference harness at [`products/services/jobApi/service.nva`](products/services/jobApi/service.nva), backed by the native durable job store and sandboxed `orchestrator` workers:

- Authenticated `/v1/jobs` API with `POST`, list, detail, cancel, idempotency keys, request IDs, stable JSON error envelopes, `429` overload backpressure, and graceful shutdown.
- Durable per-job files with atomic `fsync`+rename persistence, restart recovery for queued jobs, and interrupted-running-job failure classification.
- User scripts run in child processes with capability mask `0` by default, scrubbed environments, `PR_SET_NO_NEW_PRIVS`, rlimits, and process-group cancellation.
- Public `/healthz` and `/readyz`, authenticated `/metrics`, W3C traceparent tracing, structured metrics, and native TLS 1.3 or reverse-proxy termination.

Read the complete architecture, API contract, configuration, deployment, and security tutorial in [docs/PRODUCT_HARNESS.md](docs/PRODUCT_HARNESS.md).

---

## Terminal Documentation

Nevaarize includes a built-in developer manual that works directly in the terminal:

```bash
# Show the documentation index
nevaarize docs

# List all topics, aliases, and standard library modules
nevaarize docs list

# Read a guide topic
nevaarize docs getting-started
nevaarize docs cli
nevaarize docs language
nevaarize docs types
nevaarize docs stdlib
nevaarize docs security
nevaarize docs environment
nevaarize docs testing
nevaarize docs internals
nevaarize docs development
nevaarize docs examples
nevaarize docs troubleshooting

# Read a standard library module reference
nevaarize docs module orchestrator
nevaarize docs module task
nevaarize docs module http

# Search the embedded manual
nevaarize docs search capability

# Print the complete embedded manual
nevaarize docs all

# Machine-readable JSON output for AI agents (works with any subcommand)
nevaarize docs --json
nevaarize docs list --json
nevaarize docs module baremetal --json
nevaarize docs search capability --json

# Alias for docs
nevaarize guide cli
```

`nevaarize docs module <name>` prints the canonical Markdown reference from `docs/stdlib/<name>.md` when the repository docs directory is available, and falls back to the embedded module summary when the binary is relocated without documentation files. Set `NEVAARIZE_DOCS_DIR=/path/to/nevaarize/docs` to select an explicit docs root.

---

## Quick Start

### Prerequisites

- **Linux x86-64**: x86-64-v2 baseline (SSE4.2, POPCNT, CMPXCHG16B). SIMD routines detect AVX2/AVX-512 at runtime and fall back safely.
- **C++26 compiler**: Clang 18 or newer (default) or GCC 14 or newer supporting `-std=c++26`.
- **Build tools**: GNU `make`, Python 3 (for the dependency policy guard and test runners), and Docker for the sandbox test workflow.
- **Runtime dependencies**: none. The static release binary links only allowlisted system C/C++ runtime libraries.

### Build and Run

```bash
git clone https://github.com/gtkrshnaaa/nevaarize.git
cd nevaarize

# Build release binary directly
make

# Build deterministic release archive (dist/)
make package

# Or build inside the resource-capped Docker sandbox
./scripts/test.sh build

# Verify the binary
./bin/nevaarize --version

# Run an example
./bin/nevaarize examples/basics.nva

# Open the terminal documentation
./bin/nevaarize docs
```

### Mandatory Docker Sandbox for Tests

All builds, tests, fuzzers, sanitizers, and benchmarks should run through `scripts/test.sh`. The runner samples current host capacity and caps each container at **50 percent of currently free CPU and RAM**, enforces a swap limit equal to the memory limit, and refuses to start below safety floors.

```bash
./scripts/test.sh build             # Dependency guard and release build
./scripts/test.sh run examples/basics.nva
./scripts/test.sh all               # Core suites, docs, installer, validator, orchestrator, backlog
./scripts/test.sh docs              # Terminal docs CLI regression suite
./scripts/test.sh installer         # Curl installer archive build/install tests
./scripts/test.sh backlog           # Reconciled 245-case algorithm backlog audit
./scripts/test.sh sandbox           # Monotonic capability and process sandbox contract
./scripts/test.sh stdlib            # Sync, crypto, JSON property, and durable IO expansion suite
./scripts/test.sh performance       # Strict-default and opt-in benchmark contract suite
./scripts/test.sh packaging         # Deterministic release archive, checksum, and extraction gate
./scripts/test.sh lsp               # Language Server Protocol diagnostics, hover, completion gate
./scripts/test.sh product           # Durable /v1/jobs product API end-to-end suite
./scripts/test.sh validator         # Lexer/parser/grammar fixtures
./scripts/test.sh orchestrator      # Process supervision and policy gate
./scripts/test.sh stability         # Clustered engine stability proof
./scripts/test.sh adequacy          # Computational adequacy (100/100)
./scripts/test.sh backend           # HTTP/backend hardening gate
./scripts/test.sh invariants        # GC, codegen, bridge, handle and model audits
./scripts/test.sh examples-stress   # Full example corpus under stress-GC
./scripts/test.sh verify            # Full multi-layer verification pipeline
```

```bash
# Cross-check optimized JIT, no-opt JIT, and reference evaluator
./scripts/test.sh run --verify-jit tests/golden/arithmeticAndPromotion.nva

# Compile standalone Linux x86-64 ELF64 binary (Tier 1 pure freestanding or Tier 2 full runtime)
./bin/nevaarize build examples/basics.nva -o app
./bin/nevaarize build app.nva -to app --aot-pure

# Permanent regression suite (mandatory: every bug fix adds a new case under tests/regressions/)
./bin/nevaarize tests/regressions/runRegressions.nva
```

Docker Compose alternatives are available in `docker-compose.yml`:

```bash
docker compose run --rm test
docker compose run --rm valgrind
```

---

## Command-Line Interface

| Command or option | Purpose |
|:---|:---|
| `nevaarize file.nva [args...]` | Compile and execute a script with the native JIT. Arguments after the script path are forwarded to `system.args()`. |
| `nevaarize -i`, `--interactive`, `--repl` | Start the native JIT interactive REPL (`exit`, `help`, `clear`, `reset`). |
| `nevaarize -grammar <file\|dir> [...]` | Run the static validator on files or directories. Exits non-zero when errors are found. |
| `nevaarize --jit-no-opt file.nva` | Execute with JIT specializations disabled. |
| `nevaarize --eval-oracle file.nva` | Execute with the native C++26 reference AST evaluator. |
| `nevaarize --ir-opt file.nva` | Run the AST -> IRModule -> Optimizer pipeline. |
| `nevaarize --verify-jit file.nva` | Compare optimized JIT, no-opt JIT, and evaluator exit codes and output. |
| `nevaarize docs [topic\|command]` | Print terminal documentation (`list`, `all`, `search`, `module <name>`, topics). |
| `nevaarize guide [topic\|command]` | Alias for `nevaarize docs`. |
| `nevaarize lsp` | Run the Language Server Protocol server over stdin/stdout for diagnostics, hover, completion, navigation, symbols, semantic tokens, and code actions. |
| `nevaarize dap` | Run the Debug Adapter Protocol server over framed stdin/stdout with breakpoints, stepping, stack traces, scopes, and bounded local variable inspection. |
| `nevaarize --profile file.nva` | Execute with the normal engine and emit a deterministic JSON execution profile summary on stderr. |
| `nevaarize --dump-asm file.nva` | Execute and emit deterministic JIT image byte rows with source span annotations on stderr. |
| `nevaarize fmt [--check] <file...>` | Format Nevaarize source files deterministically; `--check` reports drift without writing. |
| `nevaarize -h`, `--help` | Print CLI usage summary. |
| `nevaarize -v`, `--version` | Print version and build identity. |

Run `nevaarize docs cli` for full option semantics, diagnostics formats, exit codes, and examples.

---

## Language Overview

Nevaarize is dynamically typed with runtime type tags, strict lexical validation, and a compact syntax. Identifiers may not contain underscores: use `camelCase` for variables/functions/fields and `PascalCase` for structs.

```nva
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

tasks = [Task("Deploy", 5), Task("Docs", 2)]
for (task in tasks) {
    if (task.priority >= 3) {
        print(task.name, score(task))
    }
}

start = t.nanos()
result = await processTask(tasks[0])
elapsedNs = t.nanos() - start
print(result, "elapsedNs:", elapsedNs)
```

Core language rules:

- **Statements** end at newline, semicolon, or closing brace. `return`, `throw`, and `import` reject trailing tokens.
- **Functions** use `function` or `function`; `async function` returns a task handle consumed by `await`. `return` is valid only inside functions.
- **Control flow**: parenthesized `if`/`elif`/`else`, `while`, `for (item in iterable)`, `break`, `continue`, and `try`/`catch`/`finally`/`throw`.
- **Structs**: fields are comma, newline, or semicolon separated; duplicate fields and duplicate function parameters are rejected.
- **Strings and numbers**: supported escapes are `\n`, `\t`, `\r`, `\\`, `\"`, `\'`, and `\0`. Raw control characters, malformed escapes, `1.`, bad exponents, and numeric suffixes are rejected.
- **Imports**: `import stdlib <module> as <alias>` and `import "path.nva" as <alias>`. Local paths resolve relative to the importing source file and are validated recursively.
- **Types**: `int` (64-bit signed), `float` (IEEE-754 double), `bool`, runtime `nil` values (tag `3`, produced by APIs; no source literal keyword), `string` (binary-safe immutable bytes), `array`, `map` (typed keys with numeric coercion), `struct`, `function`, `native`, and `async` (type tag `10`).
- **Default floating point** uses strict sequential IEEE-754 accumulation in optimized JIT, no-opt JIT, and the evaluator. `NEVAARIZE_FLOAT_REASSOC=1` opts into reassociation for benchmark experiments.

Run `nevaarize docs language` and `nevaarize docs types` for the complete reference. Formal specifications live in [docs/spec/grammar-syntax.md](docs/spec/grammar-syntax.md), [docs/spec/type-system.md](docs/spec/type-system.md), and [docs/spec/concurrency.md](docs/spec/concurrency.md).

---

## Standard Library

All modules are native C++26 implementations with no external packages. Each module is documented under [docs/stdlib/](docs/stdlib/README.md) and available through `nevaarize docs module <name>`.

| Module | Import | Highlights |
|:---|:---|:---|
| `ai` | `import stdlib ai as nn` | Tensor creation/math, layers, losses, optimizers, training, model save/load, sampling |
| `baremetal` | `import stdlib baremetal as bm` | Linux x86-64 virtual memory, typed raw regions, CPU affinity, kernel events, and zero-copy I/O |
| `buffer` | `import stdlib buffer as b` | Mutable byte buffers, capacity reservation, UTF-8 appends, explicit release |
| `claw` | `import stdlib claw as cw` | HTML parsing, CSS-style selection, CSV/JSON extraction |
| `codegen` | `import stdlib codegen as cdg` | Polyglot codegen, 6 MVP presets, 6 CRUD stacks, atomic tree writer, safe `inject`, `plan`, `rollback`, `remove`, `ephemeral`, `sweep` (20 languages, 21 methods) |
| `crypto` | `import stdlib crypto as cr` | Secure random bytes, SHA-256, HMAC-SHA-256, PBKDF2, hex/base64, constant-time equality |
| `csv` | `import stdlib csv as cv` | RFC 4180 parsing and serialization with quoted multiline fields |
| `edit` | `import stdlib edit as ed` | Atomic surgical source file editing (18 methods), line ranges, preview, unified diffs, and directory `fsync` |
| `harness` | `import stdlib harness as h` | Headless JSON line transport, capabilities, logs, metrics, sessions, worker isolation |
| `http` | `import stdlib http as hm` | Bounded HTTP/1.1 server, routes, lifecycle, stats, keep-alive client with strict framing, JSON helpers |
| `io` | `import stdlib io as io` | Console output, input, binary-safe file read/write/append/existence |
| `json` | `import stdlib json as js` | Strict RFC 8259 parsing, deterministic stringify, validation, token/stream scanning, RFC 6901 `PointerGet`, RFC 7396 `MergePatch` |
| `lock` | `import stdlib lock as lk` | Mutexes, read-write locks, wait groups, semaphores, channels, cancellation tokens, 64-bit atomics |
| `math` | `import stdlib math as mt` | Elementary, trigonometric, rounding, PRNG, and constants (`PI`, `E`) |
| `net` | `import stdlib net as nt` | TCP, UDP, Unix domain sockets, bounded timeouts, dependency-free resolver |
| `orchestrator` | `import stdlib orchestrator as orch` | Supervised process jobs, process-group signals, bounded stdout/stderr streaming, timeouts, cancel tokens, health maps |
| `regex` | `import stdlib regex as rx` | Bounded byte-oriented matching, full match, find, and replace all with step budgets |
| `simd` | `import stdlib simd as sm` | CPU feature detection and SIMD-backed vector math helpers |
| `string` | `import stdlib string as st` | Transform/search/slice, UTF-8 code points, validation, zero-copy views |
| `system` | `import stdlib system as sy` | File handles, filesystem operations, env, argv, `runProcess`, signals, explicit exit |
| `task` | `import stdlib task as tk` | Task status, `isTask`, awaiting, explicit `free` for fire-and-forget tasks |
| `time` | `import stdlib time as tm` | Monotonic clocks, epoch timestamps, date-time fields, sleep, `strftime` formatting |
| `websocket` | `import stdlib websocket as ws` | Native RFC 6455 WebSocket client and server |

Global built-ins: `print`, `write`, `len`, `type`, `int`, `float`, `str`, and `Range`.

Production backend primitives include `lock.rwlock*` and `lock.waitGroup*` coordination, RFC 8439 `crypto.ChaCha20Poly1305Encrypt`/`Decrypt` authenticated encryption, SHA-512/HMAC-SHA-512/PBKDF2-SHA-512/HKDF-SHA-256/base64url interoperability helpers, strict RFC 3339 UTC `time.parseIso8601`/`formatIso8601`, and durable `io.WriteFileAtomic` (temp file, `fsync`, atomic rename, parent directory `fsync`).

### Capabilities and Resource Policy

Capability bits gate native operations: `1` filesystem read, `2` filesystem write, `4` network, and `8` environment. `NEVAARIZE_CAPABILITY_MASK` selects the startup mask, and `harness.setCapabilities(mask)` is monotonic: it can only clear bits and never re-enables dropped capabilities. `orchestrator.setCapabilities(handle, mask)` assigns each child job an effective mask that is a subset of the parent mask. Child processes receive scrubbed environments with safe allowlist variables plus explicit overrides, set `PR_SET_NO_NEW_PRIVS`, disable core dumps, drop dumpability, close extra descriptors, and apply bounded CPU, memory, file-size, file-descriptor, and process limits. Denied operations fail closed with documented sentinel values.

The default process sandbox is an in-process hardening layer. Set `NEVAARIZE_ORCHESTRATOR_SANDBOX=1` to require new Linux user, mount, PID, network, UTS, IPC, and cgroup namespaces, a minimal read-only pivot root filesystem with tmpfs scratch, and seccomp-BPF syscall filtering. Production deployments still layer systemd or container isolation for defense in depth.

Capacity defaults are derived in realtime by a shared resource budget. Containers with finite cgroup memory or CPU limits use cgroup v2/v1 metrics and ignore host `/proc/meminfo`; host installs and uncapped containers use `MemAvailable` plus optional Linux PSI pressure signals. The snapshot refreshes every 500 ms by default, shrinks quickly under pressure, restores capacity smoothly when headroom returns, keeps the last valid limits on probe failure, and reports stale state. Explicit environment variables override derived defaults, `0` keeps its documented unlimited or disabled meaning, and `NEVAARIZE_SMART_LIMITS=0` restores legacy static defaults.

Key limits are configurable through environment variables such as `NEVAARIZE_MAX_MEMORY_BYTES`, `NEVAARIZE_MAX_PARSE_DEPTH`, `NEVAARIZE_MAX_CALL_DEPTH`, `NEVAARIZE_MAX_HANDLES`, `NEVAARIZE_JSON_MAX_BYTES`, `NEVAARIZE_JSON_MAX_DEPTH`, `NEVAARIZE_BUFFER_MAX_BYTES`, `NEVAARIZE_HTTP_MAX_BODY_BYTES`, `NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET`, `NEVAARIZE_HTTP_MAX_CONNECTIONS`, `NEVAARIZE_HTTP_WORKERS`, `NEVAARIZE_ORCHESTRATOR_MAX_JOBS`, `NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES`, `NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS`, `NEVAARIZE_WORKER_MEMORY_BYTES`, `NEVAARIZE_SMART_LIMITS`, `NEVAARIZE_RESOURCE_REFRESH_MS`, `NEVAARIZE_WORKER_NOFILE`, `NEVAARIZE_WORKER_FSIZE_BYTES`, and `NEVAARIZE_WORKER_MAX_PROCESSES`. See [docs/stdlib/README.md](docs/stdlib/README.md#resource-policy) or run `nevaarize docs environment` for the full table with defaults.

---

## Validation and Testing

The static validator (`-grammar`) checks lexical rules, syntax, naming, semantics, duplicate declarations, unknown stdlib modules/methods, recursive local imports, imported-file diagnostics, and performance hints without executing code:

```bash
./bin/nevaarize -grammar examples/basics.nva
./bin/nevaarize -grammar examples/
./scripts/test.sh validator
```

The repository verification matrix includes:

- **Golden, negative, and torture suites**: 24 checks across release, stress-GC, ASan/LSan, and UBSan binaries.
- **Terminal docs suite**: 68 checks for index/list/aliases/topics/modules/search/all/help/error paths, canonical docs loading, embedded fallbacks, and method coverage.
- **Language hygiene suite**: 3 checks scanning every repository text file for non-English Indonesian prose markers, em dash characters, and emoji-like code points, with temporary-fixture detection self-tests; run through `./scripts/test.sh hygiene`, `docs`, `all`, and full verification.
- **Optional static typed mode suite (G005)**: 46 core checks (`1288/1288` legacy equivalence, typed examples, positive/negative syntax & type rules, runtime boundary parity, LSP diagnostics), 6 torture checks, and 3 paired dynamic-vs-typed benchmark overlay checks; run through `./scripts/test.sh typed`.
- **Installer suite**: 31 checks covering real source archive extraction, release build, atomic install, clean progress-bar output, bounded failure logs, version and smoke execution, cleanup, error paths, and install documentation inside the Docker sandbox.
- **Algorithm backlog audit**: 5 checks covering the reconciled 245-case inventory, completed checkboxes, target existence under `examples/richcodesample/`, zero-pending todo status, documentation hygiene, and clean release execution of all 245 targets with exit 0 and zero `[FAIL]` output.
- **Capability and process sandbox suite**: 9 checks across JIT, no-opt JIT, and evaluator modes covering monotonic capability masks, startup mask enforcement, per-job masks, external executable opt-in denial, environment scrubbing, explicit environment overrides, `no_new_privs`, rlimits, file-descriptor closure, and subprocess cleanup.
- **Production stdlib expansion suite**: 10 checks covering read-write lock and wait-group concurrency behavior, RFC 8439 ChaCha20-Poly1305 vectors/roundtrips/tamper rejection, SHA-512/HMAC-SHA-512/PBKDF2-SHA-512/HKDF-SHA-256/base64url vectors, RFC 6901 JSON Pointer and RFC 7396 Merge Patch vectors/errors/immutability/depth limits, ISO-8601 UTC parsing/formatting/offset/leap-year/rejection behavior, atomic durable file writes and cleanup, capability-denied atomic writes, grammar validation, and documentation coverage across JIT, no-opt, and evaluator modes.
- **JSON property conformance suite**: 2 deterministic checks using independent Python RFC 6901 and RFC 7396 oracles over 136 pointer property cases and 75 merge-patch property cases across optimized JIT, no-opt JIT, and evaluator modes, including input immutability; wired into `./scripts/test.sh stdlib`, `all`, and full verification. The JSON fuzz target also exercises `PointerGet` and `MergePatch` on arbitrary parsed inputs.
- **Dynamic resource budget suite**: 22 checks covering cgroup v2, cgroup v1, host fallback, PSI pressure, high-capacity expansion, explicit env and zero precedence, smart-off legacy defaults, startup diagnostics, derived GC/buffer/handle/orchestrator limits, HTTP 503 connection and active-body admission, realtime shrink/restore, and stale snapshot retention; wired into `./scripts/test.sh resources`, `all`, and full verification.
- **Performance benchmark contract suite**: 2 checks executing `benchmarks/languagebench/benchNevaarize.nva` under strict-default and opt-in reassociation environments and validating finite positive metrics for Integer Add, Double Arith, String Concat, Array Push, and Struct Access; wired into `./scripts/test.sh performance`, `all`, and full verification.
- **Release packaging suite**: 9 checks covering package CLI/help/error handling, manifest/checksum metadata, deterministic archive layout and modes, extracted binary version/smoke/canonical docs execution, byte-identical rebuild determinism, `--version` override naming, and Makefile/test/documentation wiring; wired into `./scripts/test.sh packaging`, `all`, and full verification.
- **Language Server Protocol suite**: 11 core plus 14 extended checks covering CLI help advertisement, initialize capabilities, valid and syntax-error diagnostics, full and incremental `didChange`, local import resolution from `file://` URIs, `didClose` clearing, module hover, alias method completion, definition, references, rename, document and workspace symbols, signature help, semantic tokens, code actions, unknown-method errors, and clean shutdown/exit lifecycle over framed stdio; wired into `./scripts/test.sh lsp`, `all`, and full verification.
- **Formatter suite**: 8 checks covering deterministic indentation and whitespace normalization, `--check` drift reporting, idempotence, parse equivalence, comment and string preservation, fail-closed invalid syntax handling, atomic writes, and CLI help.
- **Bounded regex suite**: 5 checks covering validation, full match, substring match, find, replace-all, deterministic step-budget failure on pathological patterns, and mode parity across release, no-opt, and evaluator.
- **Debug tooling suite**: 15 checks covering DAP initialize, launch, breakpoints, stack traces, scopes, variable snapshots, stepping, continue/termination, deterministic profiler JSON, and JIT disassembler byte and span output.
- **Product harness suite**: 35 end-to-end checks against the real `/v1/jobs` service covering startup, health/readiness, bearer and API-key auth, invalid credential rejection without echo, request ID regeneration, validation errors, script size limits, encoded path traversal rejection, durable interrupted/queued recovery, `202` creation, queue overload `429`, queued/running cancellation, idempotency replay, capability-zero worker execution, burst output integrity across pipe capacity, detail/list pagination, Prometheus metrics, graceful SIGTERM shutdown, token-free logs, and restart persistence.
- **Validator suite**: 43 deterministic valid and invalid fixtures with expected grammar and runtime exits/diagnostics.
- **Diagnostics suite**: 18 checks covering source-located bounded stack traces for nested calls, exception propagation, async worker errors, import boundaries, recursion overflow, and undefined variables across release, no-opt JIT, and evaluator modes.
- **Orchestrator suite**: 17 checks covering grammar, release, no-opt JIT, evaluator oracle, lifecycle, signal/graceful cancel, timeouts, blocked external opt-in, bounded output, malformed handles, capability gating, policy limits, and `--verify-jit`.
- **Adequacy**: 100/100 across semantics/differential oracle, resource policy, universality witnesses, HTTP hardening, regression/portability, and backend operations.
- **Engine stability**: 134/134 clustered checks covering semantic parity, error isolation, OOM/resource boundaries, sanitizers, fail-closed hardening, allocation fault injection, grammar matrix, bounded soak, differential parity, and regression/backend gates.
- **Backend hardening**: 32/32 checks covering HTTP limits, graceful shutdown, logging, metrics, crypto, client keep-alive reuse, stale connection recovery, strict client response framing, and bounded client behavior.
- **HTTP extension suite**: 16 checks covering chunked streaming and incremental SSE delivery, client-abort cleanup, Unix-domain listeners, middleware short-circuit, path parameters, cookie parsing and serialization, multipart parsing, and retained protocol/sidecar boundaries.
- **Differential testing**: 10,000 seeded programs checked across optimized JIT, no-opt JIT, evaluator oracle, and IR optimizer.
- **Invariants and soundness**: source-size decomposition gate for seven formerly monolithic core units and all `.inc` parts at 1000 lines or fewer, 89 guarded GC bridge entrypoints, 332 longjmp raise sites, 105 runtime handle invariants, and a 47-state/182-transition/318-invariant soundness model checker.
- **Concurrency and stress**: 6/6 ThreadSanitizer async/sync/HTTP/resolver checks, bounded memory soak, ASan/UBSan suites, Valgrind leak checks, fuzzing, and failure injection (10/10 plus ASan 4/4).
- **Example corpus**: 1,266/1,266 examples under release, stress-GC, ASan/LSan, and UBSan, plus Valgrind and deterministic example gates.
- **Dependency policy**: source/header/Makefile allowlist enforcement before compilation and static binary linkage audit after linking.
- **Persistent goals**: `goals/` tracks long-lived outcomes, append-only verification timelines, regression and repair records, and evidence requirements. The initial goal `G001` tracks the exhaustive 300+ category cross-language benchmark matrix. Run `./scripts/test.sh goals` to audit goal structure and INDEX parity; this audit is wired into `all` and full verification.
- **Benchmark matrix**: `benchmarks/` contains the G001 321-category catalog across 16 domains, checksummed implementations for Nevaarize, C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT, and Node.js, a catalog audit, and the rotating-round matrix runner. Run `./scripts/test.sh benchmarks-audit` for the fast catalog and parser gates, or `./scripts/test.sh benchmarks` for the full matrix and published results under `benchmarks/results/latest/`.

Run `nevaarize docs testing` for the full test architecture and contribution workflow.

---

## Examples

Nevaarize ships with **1,266 verified `.nva` example programs**. See `examples/verification_report.txt` for the latest generated report.

| Directory | Files | Description |
|:---|---:|:---|
| `examples/algorithm/` | 15 | Sorting, searching, math, geometry, dynamic programming |
| `examples/backend/` | 1 | Resilient HTTP service fixture |
| `examples/benchmarks/` | 1 | Benchmark suite |
| `examples/harness/` | 2 | Headless JSON harness and worker examples |
| `examples/modules/` | 6 | Multi-file local import system |
| `examples/richcodesample/` | 1219 | Broad algorithm, systems, and language samples |
| `examples/stdlibtest/` | 4 | CSV, JSON, string, and Claw stdlib tests |
| `examples/typed/` | 343 | Opt-in static typed examples (13 core + 330 functional-first catalog across 11 categories, all ending with `main()`) |
| `examples/*.nva` | 12 | Standalone basics, async, maps, exceptions, SIMD, and concurrency samples |
| **Total** | **1266** | Full corpus verified across release, stress-GC, ASan/LSan, and UBSan |

```bash
./scripts/test.sh run examples/basics.nva
./scripts/test.sh examples-stress
./scripts/test.sh examples-valgrind
bash examples/runExamples.sh
```

---

## Performance Highlights

> Benchmarks executed in an isolated Ubuntu 26.04.1 LTS Docker sandbox on **Intel Core Ultra 5 115U | 15 GB RAM**. Every process was pinned to CPU 0 and warmed before each run, with artifacts built before timing. Results are indicative and vary by hardware. See [`benchmarks/languagebench/battle_report_strict.txt`](benchmarks/languagebench/battle_report_strict.txt) for the strict-default record and [`benchmarks/languagebench/battle_report.txt`](benchmarks/languagebench/battle_report.txt) for the opt-in reassociation record.

| Category | Strict-Default Performance | Comparison |
|:---|:---|:---|
| Integer Add | 16,294M ops/sec | 1.03x over Zig in same run (checksummed) |
| Double Arith | 2,088M ops/sec | Strict sequential IEEE-754; 15,258M with opt-in reassociation |
| String Concat | 2,912M ops/sec | 1.76x over Zig in same run (length-checked) |
| Array Push | 826M ops/sec | 1.85x over Zig in same run (checked length/last value) |
| Struct Access | 4,072M ops/sec | 1.95x over Zig in same run (checksummed accumulator) |
| Peak Memory Usage | 7.47 MB peak | Lowest overall, 532 KB below Zig in same run |

Strict sequential IEEE-754 accumulation is the default in optimized JIT, no-opt JIT, and the reference evaluator and matches the evaluator bit-for-bit. Setting `NEVAARIZE_FLOAT_REASSOC=1` opts into the reassociation report's higher double-arithmetic throughput without changing default semantics. Backend HTTP and strict JSON harness comparisons are tracked in [`docs/harness/BENCHMARKS.md`](docs/harness/BENCHMARKS.md).

---

## Architecture

```
Source Code (.nva)
       |
       v
   [Lexer] -----> tokens + lexical diagnostics
       |
       v
   [Parser] ----> flattened AST + syntax diagnostics
       |
       +-----> -grammar static validator (naming, semantics, imports, perf)
       |
       +-----> --ir-opt AST -> IRModule -> Optimizer path
       |
       +-----> --eval-oracle native C++26 reference evaluator
       |
       v
   [JIT] -------> Linux x86-64 machine code -> execute
```

Key internals:

- **Direct code generation**: AST nodes compile to raw machine instructions in executable memory; there is no bytecode interpreter on the production path.
- **Type specialization**: dual-word value/type-tag slots, register allocation for GPR/XMM values, constant hoisting, loop peepholes, and hardware trap recovery.
- **Mark-sweep GC**: precise JIT frame slot maps and register root maps, safepoint trampolines, typed container tracing, cycle-safe async cloning, configurable memory budget, and optional `STRESS_GC` / GC verification modes.
- **Async/await**: pooled worker tasks with cross-thread exception propagation, thread-local GC arenas, and explicit task release.
- **Native stdlib and bridges**: C++26 module runtimes with case-insensitive validator metadata, JIT bridge declarations, evaluator dispatch, and fail-closed error propagation under `JITExecutionGuard`.
- **Zero external dependencies**: no LLVM, no third-party libraries, no package manifests, and no dynamic loading APIs.

Detailed internals: [JIT architecture](docs/internals/jit-architecture.md), [runtime contract](docs/internals/runtime-contract.md), [soundness model](docs/internals/soundness-model.md), [dependency policy](docs/internals/dependency-policy.md), and [backend guide](docs/internals/backend-guide.md).

---

## Security and Deployment

- Release binaries are static and audited against a strict system-runtime linkage allowlist.
- Capability bits are monotonic: startup `NEVAARIZE_CAPABILITY_MASK` sets the ceiling, `harness.setCapabilities` can only drop bits, and `orchestrator.setCapabilities` assigns per-job child masks that cannot exceed the parent mask.
- Child processes run with scrubbed environments, `PR_SET_NO_NEW_PRIVS`, zero core dumps, `umask 077`, bounded CPU/memory/file-size/file-descriptor/process rlimits, closed extra descriptors, and process-group timeout kills. Parent secrets are not inherited unless explicitly passed through `orchestrator.setEnv`.
- Resource limits fail closed with deterministic errors or policy return values rather than undefined behavior.
- Native TLS 1.3, HTTP/2 frame helpers, and RFC 6455 WebSocket transport are available for controlled in-tree services. HTTP/3/QUIC and external SQL/cache/queue wire protocols remain reverse-proxy or sidecar boundaries; keep listeners on `127.0.0.1` when co-located with a proxy.
- The orchestrator supervises child process groups with capability checks, per-job masks, environment scrubbing, `/dev/null` stdin, bounded output capture, timeouts, graceful cancellation escalation, and explicit health/status maps. The runtime hardening contract is layered inside an outer systemd or container boundary with cgroups v2 and Linux namespaces for stronger isolation.
- Run untrusted scripts through the opt-in OS sandbox (`NEVAARIZE_ORCHESTRATOR_SANDBOX=1`), the durable job API, or dedicated Docker test commands. Native Ed25519 release signing uses `NEVAARIZE_RELEASE_SEED_HEX` and offline verification through `scripts/verify_release.py`.

See the canonical [security model and deployment boundaries](docs/SECURITY.md), [production backend guide](docs/internals/backend-guide.md), [docs/stdlib/orchestrator.md](docs/stdlib/orchestrator.md), and `nevaarize docs security`.

---

## Documentation Map

- **GitHub Wiki**: [Nevaarize Wiki](https://github.com/gtkrshnaaa/nevaarize/wiki) for organized installation, language, standard library, internals, security, testing, benchmarks, troubleshooting, and community guides.
- **Terminal manual**: `nevaarize docs` (topics: overview, getting-started, cli, language, types, stdlib, security, environment, testing, internals, development, examples, troubleshooting; modules: all 19 stdlib modules).
- **Root README**: this file.
- **Language specifications**: [docs/spec/grammar-syntax.md](docs/spec/grammar-syntax.md), [docs/spec/type-system.md](docs/spec/type-system.md), [docs/spec/concurrency.md](docs/spec/concurrency.md).
- **Standard library references**: [docs/stdlib/README.md](docs/stdlib/README.md) and per-module files under `docs/stdlib/`.
- **Security**: [docs/SECURITY.md](docs/SECURITY.md) for the canonical threat model, trust boundaries, residual risks, deployment checklist, and verification mapping.
- **Internals and verification**: [docs/internals/README.md](docs/internals/README.md), [runtime contract](docs/internals/runtime-contract.md), [stability contract](docs/internals/stability-contract.md), [soundness model](docs/internals/soundness-model.md), [JIT architecture](docs/internals/jit-architecture.md), [testing and hardening status](docs/internals/testing-and-hardening-plan.md), [backend guide](docs/internals/backend-guide.md), [dependency policy](docs/internals/dependency-policy.md).
- **Installation guide**: [docs/INSTALLATION.md](docs/INSTALLATION.md).
- **Release packaging guide**: [docs/RELEASE.md](docs/RELEASE.md).
- **Editor integration and LSP**: [docs/EDITORS.md](docs/EDITORS.md).
- **Product harness guide**: [docs/PRODUCT_HARNESS.md](docs/PRODUCT_HARNESS.md) and [`products/services/jobApi/service.nva`](products/services/jobApi/service.nva).
- **Algorithm backlog record**: [tests/backlog/todo/planned-uncompleted-work/README.md](tests/backlog/todo/planned-uncompleted-work/README.md) and [245 completed cases](tests/backlog/todo/planned-uncompleted-work/UNPROVISIONED_ALGORITHM_CASES.md).
- **Getting started and language guides**: [docs/mddocs/GETTINGSTARTED.md](docs/mddocs/GETTINGSTARTED.md), [docs/mddocs/LANGUAGEREFERENCE.md](docs/mddocs/LANGUAGEREFERENCE.md).
- **Static documentation site**: [docs/index.html](docs/index.html) and pages under `docs/pages/`.
- **Harness docs**: [docs/harness/protocol.md](docs/harness/protocol.md), [docs/harness/BENCHMARKS.md](docs/harness/BENCHMARKS.md).

---

## Contributing and Style

- Read the [Code of Conduct](CODE_OF_CONDUCT.md) and [Contributing Guide](CONTRIBUTING.md) before opening issues or pull requests. The repository is public, but it is currently maintained by a single author, so external pull requests may not be reviewed or answered promptly.
- Use `camelCase` for variables, functions, parameters, fields, and aliases; `PascalCase` for structs. Underscores are rejected in all identifiers.
- Keep changes scoped to an active task in `tasks/` with `tasks/CURRENT.md` locked, make atomic commits referencing the task, and record verification evidence before closing tasks.
- Follow the strict C++26 stdlib plus allowlisted POSIX/Linux header policy. Do not add package manifests, vendored code, external link flags, or dynamic loading.
- Run all builds and tests inside the Docker sandbox via `./scripts/test.sh`; do not install persistent services or run toolchains on the host root.
- Keep documentation synchronized across `README.md`, `docs/`, the GitHub Wiki, and the embedded terminal docs in `core/src/docs*.cpp`.
- All authored source, documentation, comments, and commit messages use English with no emojis and no em dashes.

---

## License

MIT License. See [LICENSE](LICENSE) for details.

---

<p align="center">
  <strong>Nevaarize</strong> - Native JIT Performance, Zero Compromise
</p>
