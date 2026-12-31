# Getting Started with Nevaarize

Nevaarize is a native Linux x86-64 JIT programming language implemented in C++26 with zero external runtime dependencies. This guide covers installation, prerequisites, building, running, validating, and testing your first programs.

## Quick Install

Install the binary into `$HOME/.local/bin/nevaarize` with the raw GitHub installer:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash
```

Use `-fsSL` with a single `f`. The installer downloads the source archive, builds the static release binary with the dependency guard, verifies it, and prints PATH guidance when needed. For the complete tutorial covering options, PATH setup, manual installation, updates, and uninstall, see [Installation Guide](../INSTALLATION.md).

## Prerequisites

- **Linux x86-64**: x86-64-v2 baseline required (SSE4.2, POPCNT, CMPXCHG16B).
- **C++26 compiler**: Clang 18+ (default) or GCC 14+ supporting `-std=c++26`.
- **Build tooling**: GNU `make`, Python 3 for the dependency policy guard and test runners, and Docker for the sandbox workflow.
- **Runtime dependencies**: none. The release binary is static and links only allowlisted system runtime libraries.

## Building from Source

```bash
git clone https://github.com/gtkrshnaaa/nevaarize.git
cd nevaarize

# Build the static release binary
make

# Or build inside the resource-capped Docker sandbox
./scripts/test.sh build

# Verify installation
./bin/nevaarize --version
```

The strict dependency policy guard runs automatically before compilation and after linking. See [dependency policy](../internals/dependency-policy.md) for the allowlist.

## Terminal Documentation

Nevaarize includes a complete developer guide directly in the binary:

```bash
./bin/nevaarize docs
./bin/nevaarize docs list
./bin/nevaarize docs getting-started
./bin/nevaarize docs cli
./bin/nevaarize docs language
./bin/nevaarize docs module math
./bin/nevaarize docs search json
./bin/nevaarize docs all
```

`nevaarize guide` is an alias for `nevaarize docs`. Module pages load canonical Markdown files from `docs/stdlib/<name>.md` when available and fall back to embedded summaries otherwise.

## Your First Program

Create `hello.nva`:

```nva
print("Hello, Nevaarize!")
```

Run it:

```bash
./bin/nevaarize hello.nva
```

Or inside the Docker sandbox:

```bash
./scripts/test.sh run hello.nva
```

Script arguments after the script path are forwarded to the program:

```bash
./bin/nevaarize app.nva alpha beta
```

Inside the script, `system.args()` and `system.argv()` return the arguments after the script path.

## Inline One-Liners and Stdin (Shell Automation)

Because Nevaarize uses braces `{ ... }` instead of significant indentation, single-line scripts run safely with `-e`, `--eval`, or `-c` (no temp file required), and multi-line scripts run directly from stdin with `-`:

```bash
./bin/nevaarize -e 's = 0; i = 0; while (i < 10) { s = s + i; i = i + 1 }; print(s)'
./bin/nevaarize -c 'import stdlib system as sys; print(sys.args())' foo bar
printf 'print("ok:", 6 * 7)\n' | ./bin/nevaarize -
./bin/nevaarize - << 'NVA'
import stdlib json as j
print(j.Stringify({"ok": true}))
NVA
```

## Interactive REPL

```bash
./bin/nevaarize -i
./bin/nevaarize --interactive
./bin/nevaarize --repl
```

REPL commands are `exit`/`quit`, `help`, `clear`, and `reset`. The REPL uses the native JIT.

## Language Basics

Identifiers may not contain underscores. Use camelCase for variables, functions, parameters, fields, and aliases; use PascalCase for structs.

### Variables and Types

```nva
x = 10
ratio = 3.14
name = "Nevaarize"
active = true
items = [1, 2, 3]
index = {"alpha": 1, "beta": 2}
```

### Functions

```nva
function add(a, b) {
    return a + b
}

function greet(name) {
    return "Hello, " + name
}

print(add(2, 3), greet("World"))
```

### Control Flow

```nva
if (x > 10) {
    print("Large")
} elif (x > 5) {
    print("Medium")
} else {
    print("Small")
}

for (i in Range(1, 6)) {
    print(i)
}

while (x > 0) {
    x = x - 1
}
```

Conditions require parentheses around them. Statements end at newline, semicolon, or a closing brace.

### Arrays and Structs

```nva
arr = [1, 2, 3]
arr.push(4)
print(arr[0], len(arr))

struct Point {
    x,
    y
}

p = Point(10, 20)
print(p.x, p.y)
p.x = 11
```

Struct fields are separated by commas, newlines, or semicolons. Same-line fields require separators (`struct Pair { left, right }`), and duplicate fields are rejected.

### Async Functions

```nva
import stdlib task as a

async function fetchTask(id) {
    return "result-" + str(id)
}

task = fetchTask(7)
print(a.isTask(task))
print(await task)
```

Async functions return task handles (type tag `10`). `await` waits for completion and propagates worker exceptions. Use `task.free(task)` for tasks that will not be awaited.

## Imports and Modules

```nva
import stdlib math as m
import "lib/helpers.nva" as helpers
```

Local imports resolve relative to the importing source file, independent of the current working directory:

```nva
// File: project/src/main.nva
import "utils/math.nva" as mathUtils
import "../shared/config.nva" as cfg
```

The static validator resolves and validates local imports recursively and reports imported-file diagnostics.

## Standard Library

All modules are imported with `import stdlib <module> as <alias>`:

- `ai`, `async`, `buffer`, `claw`, `crypto`, `csv`, `harness`, `http`, `io`, `json`, `math`, `net`, `orchestrator`, `simd`, `string`, `sync`, `system`, `time`.

Example:

```nva
import stdlib json as j
import stdlib math as m
import stdlib time as t

doc = j.ParseJSONString("{\"value\": 9}")
root = m.Sqrt(doc["value"])
print("sqrt:", root, "formatted:", t.format("%Y-%m-%d"))
```

See [stdlib reference](../stdlib/README.md) or run `./bin/nevaarize docs stdlib`.

## Validation and Testing

Validate source without executing it:

```bash
./bin/nevaarize -grammar hello.nva
./bin/nevaarize -grammar examples/
./bin/nevaarize -grammar tests/validator/fixtures/valid/
```

Run execution mode parity checks:

```bash
./bin/nevaarize --jit-no-opt hello.nva
./bin/nevaarize --eval-oracle hello.nva
./bin/nevaarize --verify-jit hello.nva
```

Run tests inside the Docker sandbox:

```bash
./scripts/test.sh all
./scripts/test.sh docs
./scripts/test.sh validator
./scripts/test.sh orchestrator
./scripts/test.sh sandbox
./scripts/test.sh product
./scripts/test.sh stability
./scripts/test.sh verify
```

Always use `./scripts/test.sh` for builds, tests, fuzzing, and benchmarks. The sandbox caps containers at 50 percent of currently free host CPU and RAM and protects the host root from unbounded resource use.

## Next Steps

- Read [LANGUAGEREFERENCE.md](LANGUAGEREFERENCE.md) for the complete language guide.
- Run `./bin/nevaarize docs list` and explore terminal topics.
- Inspect the 1,748 example programs under `examples/`, the 120 verified smart hybrid pointer and `baremetal` W^X examples under `examples/pointers/`, and the 39+ opt-in static typed examples under `examples/typed/`.
- Compile standalone static Linux x86-64 ELF64 binaries with `./bin/nevaarize build app.nva -o app` (see [docs/spec/aot.md](../spec/aot.md) or run `./bin/nevaarize docs aot`).
- Run `./scripts/test.sh typed` to verify G005/G006 static typed mode, legacy parse equivalence, torture cases, and dynamic-vs-typed parity.
- Read the [verification status](../internals/testing-and-hardening-plan.md) and [runtime contract](../internals/runtime-contract.md).
