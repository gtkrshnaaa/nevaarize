#include "docs_internal.hpp"

namespace nevaarize::docs::detail {

std::string_view overview() {
    return R"NVA_DOC(NEVAARIZE OVERVIEW
=================
Nevaarize is a native Linux x86-64 programming language and JIT compiler built
entirely in C++26 with zero external runtime dependencies. Source files use the
.nva extension and compile directly from an abstract syntax tree into Linux
x86-64 machine code at runtime.

TARGET CONTRACT
---------------
- Operating system: Linux on x86-64.
- Compiler baseline: x86-64-v2 (SSE4.2, POPCNT, CMPXCHG16B).
- Release binary: static, self-contained, and linked only against allowlisted
  system C/C++ runtime libraries.
- Dependencies: C++26 standard library, compiler intrinsics, and allowlisted
  Linux/POSIX interfaces only. No package manifests, vendored code, or dynamic
  loading APIs are permitted.

DESIGN HIGHLIGHTS
-----------------
- Direct JIT: the compiler emits machine instructions into executable pages
  instead of interpreting bytecode.
- Runtime type specialization: values carry a 64-bit value word and a 64-bit
  type tag; the JIT specializes hot operations using runtime type knowledge.
- Reference oracle: --eval-oracle executes the same AST with a native C++
  evaluator so scripts can be cross-checked against --jit-no-opt and optimized
  JIT with --verify-jit.
- Mark-sweep GC: precise JIT frame and register root maps, typed container
  tracing, configurable memory budget, safepoint trampolines, and cycle-safe
  async cloning.
- Async concurrency: async function dispatches work to a worker thread pool and
  returns a task handle consumed by await.
- Standard library: 19 native modules covering math, time, IO, HTTP, JSON, CSV,
  HTML crawling, strings, buffers, crypto, networking, synchronization, process
  supervision, AI tensors, SIMD helpers, harness transport, async tasks, and
  system operations.
- Fail-closed runtime: malformed handles, invalid states, and resource budget
  exhaustion produce deterministic errors instead of undefined behavior.

PIPELINE
--------
  source.nva
     |
     v
  Lexer ------> tokens + lexical diagnostics
     |
     v
  Parser -----> flattened AST + syntax diagnostics
     |
     +-----> -grammar static validator (naming, semantics, perf hints, imports)
     |
     v
  JIT compiler ----> Linux x86-64 machine code
  IR optimizer  ----> optional --ir-opt inspection path
  Evaluator     ----> reference semantic oracle (--eval-oracle)

REPOSITORY MAP
--------------
  core/include/      Core C++ headers and shared contracts
  core/src/          Lexer, parser, AST, grammar validator, evaluator, JIT, IR
  core/src/jit/      JIT compiler, expression/statement codegen, runtime bridges
  core/stdlib/       Native standard library headers and implementations
  docs/              Language specs, stdlib references, internals, website pages
  examples/          Verified example corpus (1266 .nva files)
  services/          Reference durable /v1/jobs product harness service
  tests/             Golden, negative, torture, validator, orchestrator, sandbox, stdlib, product gates
  scripts/test.sh    Resource-capped Docker sandbox test and build orchestrator
  tasks/             Local Task-Driven Development state and history

TERMINAL DOCUMENTATION
----------------------
Run 'nevaarize docs' for the documentation index. Useful forms:
  nevaarize docs list
  nevaarize docs getting-started
  nevaarize docs cli
  nevaarize docs language
  nevaarize docs stdlib
  nevaarize docs module orchestrator
  nevaarize docs search json
  nevaarize docs all
  nevaarize guide cli
The 'guide' command is an alias for 'docs'. Canonical module Markdown pages are
loaded from docs/stdlib/<name>.md when available; otherwise embedded summaries
are printed. Set NEVAARIZE_DOCS_DIR to point at an explicit docs root.

RECOMMENDED READING ORDER
-------------------------
  1. nevaarize docs getting-started
  2. nevaarize docs cli
  3. nevaarize docs language
  4. nevaarize docs types
  5. nevaarize docs stdlib
  6. nevaarize docs testing
  7. nevaarize docs internals
  8. nevaarize docs development
  9. nevaarize docs troubleshooting
)NVA_DOC";
}

std::string_view gettingStarted() {
    return R"NVA_DOC(GETTING STARTED
===============
This guide takes a new developer from installation or a clean clone to running,
validating, and testing Nevaarize programs inside the supported environment.

PREREQUISITES
-------------
- Linux on x86-64 with x86-64-v2 support.
- Clang 18+ (default CXX) or GCC 14+ with C++26 support.
- curl and tar for the one-line source installer.
- GNU make and Python 3 for the strict dependency policy guard and test runner.
- Docker for the mandatory resource-capped sandbox scripts/test.sh workflow.
- Runtime dependencies: none. The release binary is static.

QUICK INSTALL (RAW GITHUB)
--------------------------
  curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash

Use -fsSL with a single f. The installer downloads the source archive, builds
the static release binary with the dependency guard, verifies it, and installs
$HOME/.local/bin/nevaarize. Add an option after bash -s --, for example:
  ... | bash -s -- --install-dir "$HOME/.local/bin"
  ... | bash -s -- --ref main --build-jobs 2
  ... | bash -s -- --help
Full tutorial: docs/INSTALLATION.md in the repository.

CLONE AND BUILD
---------------
  git clone https://github.com/gtkrshnaaa/nevaarize.git
  cd nevaarize
  make
  ./bin/nevaarize --version

Sandbox-first builds and tests are recommended:
  ./scripts/test.sh build
  ./scripts/test.sh clean-build
  ./scripts/test.sh shell

The sandbox dynamically caps containers at 50 percent of currently free host
CPU and RAM, enforces swap limits equal to the memory limit, and refuses to
start when headroom falls below safety minimums.

HELLO WORLD
-----------
Create hello.nva:

  print("Hello, Nevaarize!")

Run it:
  ./bin/nevaarize hello.nva
Or with a user-local install:
  nevaarize hello.nva

Run inside the sandbox:
  ./scripts/test.sh run hello.nva

Pass arguments to a script:
  ./bin/nevaarize app.nva alpha beta
Inside the script, system.args() and system.argv() return only arguments after
the script path.

INTERACTIVE REPL
----------------
  ./bin/nevaarize -i
  ./bin/nevaarize --interactive
  ./bin/nevaarize --repl

REPL commands: exit/quit, help, clear, reset. The REPL uses the native JIT and
starts with the current working directory as its source directory.

VALIDATE BEFORE RUNNING
-----------------------
The static validator checks lexical, syntactic, naming, semantic, import, and
performance rules without executing code:
  ./bin/nevaarize -grammar hello.nva
  ./bin/nevaarize -grammar examples/
  ./bin/nevaarize -grammar tests/validator/fixtures/valid/

The validator resolves local imports relative to the importing source file,
validates imported files recursively, and rejects unknown stdlib modules and
methods. It supports all 19 stdlib modules including async, orchestrator, and regex.

EXECUTION MODES
---------------
  ./bin/nevaarize hello.nva               optimized native JIT (default)
  ./bin/nevaarize --jit-no-opt hello.nva  unoptimized JIT baseline
  ./bin/nevaarize --eval-oracle hello.nva reference AST evaluator
  ./bin/nevaarize --ir-opt hello.nva      exercise AST -> IR -> optimizer path
  ./bin/nevaarize --verify-jit hello.nva  compare optimized, no-opt, and oracle

Use --verify-jit on deterministic programs to prove semantic parity across all
three execution paths. Nondeterministic output such as wall-clock time, PIDs,
or unordered scheduling must not be compared directly.

LANGUAGE IN 60 SECONDS
----------------------
  // Variables are declared on first assignment.
  x = 10
  name = "nevaarize"
  values = [1, 2, 3]
  index = {"a": 1, "b": 2}

  struct Point {
      x,
      y
  }

  function add(a, b) {
      return a + b
  }

  function total(items) {
      sum = 0
      for (item in items) {
          sum = sum + item
      }
      return sum
  }

  p = Point(3, 4)
  if (p.x > 0) {
      print("positive", add(p.x, p.y), total(values))
  }

Identifiers may not contain underscores. Use camelCase for variables and
functions and PascalCase for structs. Conditions in if/elif/while/for use
parentheses. Statements end at newline, semicolon, or closing brace.

LOCAL IMPORTS
-------------
  import "lib/math.nva" as math
  import "../shared/config.nva" as cfg

Local imports resolve relative to the importing file, never relative to the
process working directory. Nested imports also resolve relative to their own
file. Imported functions and structs become available under the module alias
and unprefixed when no local name conflicts.

STANDARD LIBRARY SAMPLE
-----------------------
  import stdlib json as j
  import stdlib math as m
  import stdlib system as sys

  data = j.ParseJSONString("{\"value\": 9}")
  root = m.Sqrt(data["value"])
  print("cwd:", sys.cwd(), "sqrt:", root)

Explore all modules with:
  nevaarize docs stdlib
  nevaarize docs module http
  nevaarize docs orchestrator

TESTING AND VERIFICATION
------------------------
  ./scripts/test.sh all        build release and run core suites
  ./scripts/test.sh hygiene    English-only repository language hygiene scan
  ./scripts/test.sh validator  syntax validator regression fixtures
  ./scripts/test.sh orchestrator  process supervision and policy gate
  ./scripts/test.sh sandbox    monotonic capability and process sandbox checks
  ./scripts/test.sh stdlib     sync/crypto/JSON/time/atomic-IO stdlib and property checks
  ./scripts/test.sh performance  strict-default and opt-in benchmark contract checks
  ./scripts/test.sh packaging    deterministic release packaging checks
  ./scripts/test.sh lsp        Language Server Protocol diagnostics/completion checks
  ./scripts/test.sh product    durable /v1/jobs product API end-to-end checks
  ./scripts/test.sh stability  clustered engine stability gate
  ./scripts/test.sh verify     full multi-layer verification pipeline

Always run tests inside the Docker sandbox via scripts/test.sh. Do not invoke
persistent services or build toolchains directly on the host root.

NEXT STEPS
----------
  nevaarize docs cli
  nevaarize docs language
  nevaarize docs types
  nevaarize docs stdlib
  nevaarize docs testing
)NVA_DOC";
}

std::string_view cli() {
    return R"NVA_DOC(COMMAND-LINE INTERFACE
=======================
The nevaarize binary runs scripts, validates source, exposes the REPL, and
prints built-in developer documentation.

SYNOPSIS
--------
  nevaarize [options] [script.nva] [script arguments...]
  nevaarize -grammar <file.nva|directory> [more paths...]
  nevaarize docs [topic|command]
  nevaarize guide [topic|command]
  nevaarize lsp

OPTIONS
-------
  -h, --help
      Print the short CLI usage summary and exit 0.

  -v, --version
      Print compiler version and build identity and exit 0.

  -i, --interactive, --repl, -repl
      Start the native JIT interactive REPL.

  -e, --eval, -c <code> [args...]
      Execute an inline Nevaarize source string directly without creating a
      temporary file. Because Nevaarize blocks are brace-delimited (not
      indentation-sensitive), single-line automation scripts with semicolons
      and braces run safely from bash:
        nevaarize -e 's = 0; i = 0; while (i < 10) { s = s + i; i = i + 1 }; print(s)'
        nevaarize -c 'import stdlib system as sys; print(sys.args())' foo bar
      Trailing arguments are forwarded to system.args().

  - [args...]
      Read and execute Nevaarize source code from stdin (pipe or heredoc):
        printf 'print("ok:", 6 * 7)\n' | nevaarize -
        nevaarize - << 'NVA'
        import stdlib json as j
        print(j.Stringify({"ok": true}))
        NVA
      Inline (<eval>) and stdin (<stdin>) runs skip top-level JIT cache files.

  -grammar <path> [path...]
      Run the static validator on files or directories. Directories are walked
      recursively for .nva files. Prints diagnostics plus summary counts and
      exits 1 when any error is found, otherwise 0. Naming warnings and
      performance hints do not fail validation. Passing no path is a usage error.

  --jit-no-opt
      Execute with JIT specializations disabled. Useful for comparing optimized
      codegen against a conservative JIT baseline.

  --eval-oracle
      Execute with the native C++26 reference AST evaluator instead of JIT.
      Serves as the independent semantic oracle for parity tests.

  --ir-opt
      Run the AST -> IRModule -> Optimizer pipeline (and code generation unless
      --eval-oracle is also selected). Used for IR inspection and verification.

  --verify-jit
      Run the script in optimized JIT, no-opt JIT, and reference evaluator modes
      in isolated child processes, then compare exit code and byte output. Prints
      a PASS line or a divergence report with the first differing byte offset.
      Cannot be combined with --jit-no-opt, --eval-oracle, or --ir-opt.

SCRIPT ARGUMENTS
----------------
Tokens after the script path are not parsed as compiler options. They are
forwarded to the script and exposed through system.args() / system.argv().

DOCS AND GUIDE COMMANDS
-----------------------
  nevaarize docs
      Show the documentation index with topics, modules, and command usage.

  nevaarize docs list
      Print topics, aliases, and standard library module names.

  nevaarize docs <topic>
      Print a topic guide. Topics support aliases, for example:
        overview / intro / about
        getting-started / quickstart / start
        cli / commands / usage / options
        language / syntax / grammar / spec
        types / type / values / memory / runtime
        stdlib / standard-library / libraries
        security / capabilities / sandbox
        environment / env / limits / resource-policy / policy
        testing / tests / verify / verification
        internals / architecture / jit / compiler / gc
        development / dev / workflow / contributing
        examples / samples
        troubleshooting / errors / diagnostics / faq

  nevaarize docs module <name>
  nevaarize docs stdlib <name>
  nevaarize docs <module-name>
      Print the reference for one standard library module. When canonical docs
      are available (docs/stdlib/<name>.md relative to the repository or
      NEVAARIZE_DOCS_DIR), the full Markdown page is printed; otherwise the
      embedded module summary is printed. Missing module names exit 1.

  nevaarize docs modules
      Print the directory of all standard library modules.

  nevaarize docs search <query terms>
      Case-insensitive search across topic metadata, embedded topic text, and
      module summaries. Prints matching lines with topic labels. Missing query
      arguments exit 1.

  nevaarize docs all
      Print the complete embedded manual: all topics followed by all module
      summaries. Use a pager if desired: nevaarize docs all | less -R

  nevaarize docs --help
      Print docs command usage and environment notes.

  nevaarize guide [arguments...]
      Exact alias for nevaarize docs [arguments...].

  NEVAARIZE_DOCS_DIR
      Optional environment variable pointing to an explicit docs root.
      Canonical module files are read from $NEVAARIZE_DOCS_DIR/stdlib/<name>.md.
      If the variable is set to a missing directory, embedded summaries are used.

LSP COMMAND
-----------
  nevaarize lsp
      Run the Language Server Protocol server over stdin/stdout using
      Content-Length framed JSON-RPC 2.0. Supports initialize, initialized,
      shutdown, exit, textDocument/didOpen, didChange, didClose, hover, and
      completion. Diagnostics come from the static validator; hover covers
      keywords, builtins, stdlib modules, and identifiers; completion covers
      global names and stdlib methods after module aliases. Editor setup is
      documented in docs/EDITORS.md.

EXIT CODES
----------
  0   Success. Includes help, version, docs topics, docs search with no matches,
      and successful script execution.
  1   Lexical, syntax, validation, runtime, usage, or docs lookup errors.
      Explicit system.exit(code) calls use code & 0xFF.
  127 Reserved for child exec failure in orchestrator/worker contexts.

DIAGNOSTICS
-----------
- Lexer and parser errors include source line and column plus a caret pointer
  with UTF-8 safe rendering for control and non-ASCII bytes.
- -grammar diagnostics show [Lline:Ccolumn], message, rule class, and summary
  counts. Imported file errors are prefixed with the imported file path.
- Runtime errors print 'Runtime error: ...' on stderr and exit 1.
- --verify-jit prints a divergence report if any mode differs.

EXAMPLES
--------
  nevaarize examples/basics.nva
  nevaarize -grammar examples/basics.nva
  nevaarize --verify-jit tests/golden/01_arithmetic_and_promotion.nva
  nevaarize docs getting-started
  nevaarize docs module orchestrator
  nevaarize docs search capability
  nevaarize guide troubleshooting
  ./scripts/test.sh run --verify-jit tests/golden/01_arithmetic_and_promotion.nva
)NVA_DOC";
}

std::string_view language() {
    return R"NVA_DOC(LANGUAGE REFERENCE
==================
Nevaarize is a dynamically typed, type-tagged language with a compact syntax
designed for native JIT execution on Linux x86-64.

LEXICAL RULES
-------------
- Source encoding: UTF-8 text in .nva files.
- Comments: single-line // comments to end of line. Block comments are not part
  of the current language.
- Identifiers: letters and digits; may not start with a digit. The No-Underscore
  Policy rejects underscores in every identifier (variables, functions, structs,
  parameters, fields, aliases, and loop variables). Lexer diagnostics report one
  clean error per offending identifier.
- Naming conventions: variables, functions, parameters, fields, and loop
  variables use camelCase; structs use PascalCase; aliases are short lowercase
  identifiers. The validator reports naming warnings/errors.
- Keywords:
    function  async  await  return
    if  elif  else  for  while  in
    break  continue  struct  import  as  stdlib
    true  false  and  or
    try  catch  throw  finally
  'function' declares functions. '!' is logical NOT; 'not' is
  not a keyword. '&&' and '||' are accepted aliases for 'and' and 'or'.
- Statement terminators: newline, semicolon, or closing brace '}'. Semicolons
  allow multiple simple statements on one line. return, throw, and import also
  require a terminator; trailing tokens on the same statement are rejected.

STRING AND NUMBER LITERALS
--------------------------
String literals use double quotes and may not span lines. Allowed escapes are:
  \n  \t  \r  \\  \"  \'  \0
Unknown escapes, raw control characters, raw newlines inside strings, a newline
immediately after a backslash, and a trailing backslash at EOF are errors.

Integer literals are decimal digits. Floating-point literals require digits
after '.' and a complete exponent for e/E forms:
  valid:   0  42  3.14  1e3  2.5E-1
  invalid: 1.  .5  1e  1e+  12abc  0x10

BOOLEAN LITERALS AND RUNTIME NIL VALUES
---------------------------------------
  true  false
Runtime APIs can produce tag 3 nil values; there is no nil keyword literal.

OPERATORS (highest to lowest precedence)
----------------------------------------
  1. Postfix:  .  ()  []                     left-to-right
  2. Unary:    -  !  ~                       right-to-left
  3. Multiply: *  /  %                       left-to-right
  4. Add:      +  -                          left-to-right
  5. Shift:    <<  >>                        left-to-right
  6. Compare:  <  <=  >  >=                  left-to-right
  7. Equality: ==  !=                        left-to-right
  8. Bitwise:  &                             left-to-right
  9. Bitwise:  ^                             left-to-right
 10. Bitwise:  |                             left-to-right
 11. Logical:  and / &&                      left-to-right
 12. Logical:  or / ||                       left-to-right

VARIABLES AND ASSIGNMENTS
-------------------------
Variables are declared by assignment:
  x = 10
  name = "nevaarize"
  arr = [1, 2, 3]
  map = {"a": 1}
  arr[0] = 7
  map["b"] = 2

Compound assignment operators are not part of the language; write x = x + 1.
Assignment targets are identifiers, member accesses (obj.field = value), and
index accesses (container[index] = value).

FUNCTIONS
---------
  function add(a, b) {
      return a + b
  }

  function greet(name) {
      return "Hello, " + name
  }

  async function compute(x) {
      return x * 2
  }

- Parameters are comma-separated identifiers in parentheses.
- Duplicate parameter names are rejected.
- Function bodies are mandatory braced blocks.
- return is valid only inside a function body and may be bare ('return') or
  carry one expression.
- Declared functions are called by name. Source-level closures and passing
  functions as higher-order callback values are not supported.
- Call depth is bounded by runtime stack policy and raises a catchable/runtime
  error instead of overflowing the native stack.

CONTROL FLOW
------------
  if (condition) {
      ...
  } elif (other) {
      ...
  } else {
      ...
  }

  while (condition) {
      ...
  }

  for (i in Range(0, 10)) {
      print(i)
  }

  for (item in array) {
      print(item)
  }

Conditions require parentheses. for iterates arrays or ranges; break and
continue are valid only inside loops and reject trailing tokens. Variables
assigned inside control blocks remain visible in the enclosing function scope.

STRUCTS
-------
  struct Point {
      x,
      y
  }

  struct Packed { left; right; }

  p = Point(3, 4)
  print(p.x, p.y)
  p.x = 10

Fields are separated by commas, newlines, or semicolons. Same-line fields need
a separator: 'struct Bad { x y }' is rejected. Duplicate field names are
rejected. Struct constructors are called by name with positional values.

EXCEPTIONS
----------
  try {
      if (bad) {
          throw "failure"
      }
  } catch (err) {
      print("caught:", err)
  } finally {
      cleanup = 1
  }

throw accepts any value. catch optionally binds the thrown value to a variable.
finally runs during normal and exceptional exits. Uncaught throws terminate the
script with a non-zero diagnostic.

IMPORTS AND MODULES
-------------------
  import stdlib math as m
  import stdlib orchestrator as orch
  import "lib/helper.nva" as helper
  import "../shared/types.nva" as shared

- Standard library module names are checked against the runtime registry of 19
  modules. Unknown modules, methods, and members are rejected by -grammar and
  at runtime.
- Local imports resolve relative to the source directory of the importing file,
  independent of the process working directory.
- Imported files are parsed and semantically validated recursively.
- Imported functions are callable as helper.functionName(...) and unprefixed
  when no local function shadows them. Imported structs are available by name.
- Cyclic imports are reported by the static validator.

VALIDATOR RULES
---------------
The -grammar pass catches malformed lexical forms, syntax errors, duplicate
function parameters and struct fields, duplicate functions, structs, and import
aliases, unknown stdlib modules/methods/members, unknown imported functions,
undefined functions and variables, missing or cyclic imports, and imported-file
errors. Function bodies may reference top-level variables declared later in the
same file (forward globals) without a false warning.

COMPLETE EXAMPLE
----------------
  import stdlib math as m

  struct Task {
      name,
      priority
  }

  function score(task) {
      return task.priority * m.Abs(task.priority)
  }

  tasks = [Task("Deploy", 5), Task("Docs", 2)]
  for (task in tasks) {
      if (task.priority >= 3) {
          print(task.name, score(task))
      }
  }

  async function doubleValue(value) {
      return value * 2
  }

  result = await doubleValue(21)
  print("result:", result)

OPTIONAL STATIC TYPED MODE (G005)
---------------------------------
Nevaarize also supports opt-in lowercase type annotations in type positions
without adding keywords or altering legacy dynamic code:
  count: int = 0
  grid: array<array<int>> = [[1, 2], [3, 4]]
  scores: map<string, int> = {"alice": 92}
  struct Point { x: float, y: float }
  function add(a: int, b: int): int { return a + b }
  async function work(n: int): int { return n * 2 }
  job: task<int> = work(21)
  value: int = await job
See 'nevaarize docs types' and examples/typed/ (13 verified examples).
)NVA_DOC";
}

std::string_view types() {
    return R"NVA_DOC(TYPE SYSTEM AND MEMORY MODEL
===========================
Nevaarize uses a uniform dual-word value representation in the JIT: each value
slot holds a 64-bit value word and a 64-bit type tag. Every runtime operation
checks or specializes on the tag, and the reference evaluator mirrors the same
observable semantics.

TYPE TAGS
---------
  0   int           64-bit signed integer
  1   float         64-bit IEEE-754 double
  2   bool          boolean (true/false)
  3   nil           null / absent value
  4   string        immutable byte string (UTF-8 text and binary-safe NULs)
  5   array         dynamic heterogeneous sequence
  6   map           hash table with typed keys
  7   struct        user-defined record with named fields
  8   function      Nevaarize function value
  9   native        native standard library function value
 10   async         async task handle

type(value) returns the numeric tag above. Example: type(42) == 0,
type(3.5) == 1, type("x") == 4, type([]) == 5, type({}) == 6.

INTEGER AND FLOAT SEMANTICS
---------------------------
- Integers are 64-bit signed values. Signed division overflow and division by
  zero raise deterministic runtime/arithmetic errors that can be caught in
  scripts in the same way as other runtime errors.
- Floats are IEEE-754 double precision. Default accumulation is strict
  sequential IEEE-754 rounding in optimized JIT, no-opt JIT, and the reference
  evaluator. Setting NEVAARIZE_FLOAT_REASSOC=1 opts into reassociation for
  performance benchmarks while the default remains bit-for-bit strict.
- Math functions follow IEEE-754 behavior where applicable; for example
  math.Sqrt(-1.0) produces NaN.
- int(), float(), and str() perform strict conversion and parsing and raise
  catchable runtime errors for invalid numeric strings.

BOOLEANS AND NIL
----------------
true and false are boolean literals. Runtime APIs can produce tag 3 nil values,
but there is no nil keyword literal in source. Boolean results compare with 1
and 0 in JIT arithmetic/logic contexts, and are printed as 1 and 0 when
formatted. Use explicit comparisons where clarity matters.

STRINGS
-------
Strings are immutable, length-tracked byte sequences. They preserve embedded
NUL bytes and arbitrary binary data. String methods include trim, split, join,
replace, splitJoin, substring, contains, indexOf, startsWith, endsWith,
toUpperCase, toLowerCase, charAt, charCodeAt, codePointAt, codePointCount,
fromCodePoint, isValidUtf8, repeat, length/byteLength, and zero-copy views. The string stdlib
module exposes the same operations as namespace calls, for example
str.trim(text) and str.split(text, ",").

ARRAYS
------
Arrays are dynamic heterogeneous vectors with runtime type metadata for
elements. Common operations:
  arr = [1, 2, 3]
  arr.push(4)
  arr.pop()
  arr.remove(index)
  arr.size() / arr.length() / len(arr)
  arr[0] = 99
  for (item in arr) { ... }

Numeric arrays and tensors expose aggregate methods: sum, mean, max, min,
argmax, argmin, norm, shape, dot, scale, and axpy. SIMD-accelerated paths are
selected by the stdlib simd/vector runtime where applicable.

MAPS
----
Maps use typed keys. Supported key kinds include int, float, bool, string, nil,
and pointer identity values. Numeric keys use numeric coercion: int, float, and
bool keys with equal numeric value collide (1, 1.0, true are the same key;
0, -0.0, false are the same key). Strings compare by exact bytes including NUL.
Nil and container keys remain distinct from numeric zero. Equal keys always hash
identically in JIT and evaluator paths.

Common map operations: literal {"k": v, 1: "one"}, index access m["k"], indexed
assignment m["k"] = v, m.has(key), m.keys(), m.values(), m.remove(key), m.size(),
len(m), and iteration over entries.

STRUCTS
-------
A struct declaration defines a fixed ordered field list. Struct instances are
heap values with type tag 7. Constructor calls create instances by field order;
p.x reads a field and p.x = value updates it. Invalid field access or assignment
to a non-struct raises a runtime error.

FUNCTIONS AND HANDLES
---------------------
Function values carry tag 8, native stdlib functions tag 9, and async task
handles tag 10. async.free(task) releases the task registry entry. Handle-based
stdlib resources (file handles, sockets, buffers, sync objects, views, JSON
streams, orchestrator jobs) validate handle ranges and fail closed on closed or
malformed handles.

CONVERSIONS AND BUILT-INS
-------------------------
Global built-ins:
  print(args...)   write values separated by spaces with trailing newline
  write(args...)   write values separated by spaces without newline
  len(value)       bytes, elements, or map entries
  type(value)      runtime type tag integer
  int(value)       strict integer conversion
  float(value)     strict double conversion
  str(value)       deterministic string conversion
  Range(start,end) integer array [start, end) for loops and iteration

GARBAGE COLLECTION
------------------
Nevaarize uses a mark-sweep collector with:
- precise JIT frame slot maps and register root snapshots at safepoints;
- invalidation-safe Roots guards across native stdlib bridge calls;
- typed tracing for arrays, maps, structs, strings, closures, and async tasks;
- cycle-safe cloning across async worker arenas;
- deterministic catchable OOM errors under the configured memory budget;
- optional STRESS_GC build and NEVAARIZE_GC_VERIFY=1 auditing in tests.

Relevant limits include NEVAARIZE_MAX_MEMORY_BYTES, NEVAARIZE_MAX_HANDLES,
NEVAARIZE_BUFFER_MAX_BYTES, NEVAARIZE_BUFFER_MAX_TOTAL_BYTES,
NEVAARIZE_JSON_MAX_BYTES, NEVAARIZE_JSON_MAX_DEPTH, NEVAARIZE_MAX_PARSE_DEPTH,
NEVAARIZE_MAX_CALL_DEPTH, NEVAARIZE_MAX_ASYNC_QUEUE, and HTTP/orchestrator
limits. See 'nevaarize docs environment' for the full table.

OPTIONAL STATIC TYPED MODE (G005)
---------------------------------
Nevaarize supports additive, opt-in lowercase type annotations in type positions:
  Binding:   count: int = 0
  Params:    function add(a: int, b: int): int { return a + b }
  Structs:   struct Point { x: float, y: float }
  Generics:  array<T>, map<K, V>, task<T> (nested >> splitting supported)
  Functions: (T1, T2) -> R
  Dynamic:   any bridges dynamic values with checked runtime unboxing

Rules:
- Dynamic mode remains the default when no annotation is present.
- Adding any annotation to a function requires all parameters to carry types.
- Adding any annotation to a struct requires all fields to carry types.
- Empty collection literals ([] and {}) require annotation context.
- Type checking runs consistently in -grammar, CLI execution, and LSP.

EXPANDED STATIC TYPE SYSTEM (G006)
----------------------------------
- void / nil / nullable T?: explicit != nil narrowing required for T? -> T
- result<T, E>: ok(v), err(e), .isOk(), .value(), .error()
- Sized primitives: i32, u32, u64, f32, byte (literal range checks + unboxed int path)
- Tuples: (T1, T2) return types and destructuring (q, r = divMod(17, 5))
- Tagged enums: enum JobState { queued, running(workerId: int), done(exitCode: int) }
)NVA_DOC";
}

} // namespace nevaarize::docs::detail
