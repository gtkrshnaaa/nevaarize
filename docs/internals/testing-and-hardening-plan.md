# Nevaarize Verification, Fuzzing, and Native JIT Hardening Plan

This document establishes the canonical engineering blueprint for elevating Nevaarize from an example-verified prototype to a production-grade language runtime capable of executing arbitrary programmatic workloads safely and deterministically.

**Architectural Constraint:** All verification harnesses, runtime guards, and compiler upgrades defined in this plan must preserve Nevaarize's core design principle: **100% pure native C++26 with zero external runtime or compiler dependencies** (no LLVM, no external VMs), executing directly to Linux x86-64 machine code and verified inside the isolated Docker sandbox (`scripts/test.sh`).

---

## 1. Global Goal

> **Guarantee that any valid Nevaarize program that fits within host CPU and RAM limits compiles cleanly and executes with deterministic, memory-safe, semantically accurate native x86-64 behavior, while any invalid input or runtime fault fails loudly with deterministic diagnostics.**

In short: syntax design and cross-file module imports are settled; runtime reliability must no longer depend on whether a pattern happens to appear in a hand-written example script. If the hardware can compute it, Nevaarize must execute it without silent corruption, register collisions, memory leaks, or undefined behavior.

---

## 2. Specific Goals

| ID | Specific Goal | Success Condition |
|:---|:---|:---|
| **SG-1** | **Generative Coverage Over Infinite Program Space** | Automated differential testing and grammar-aware fuzzing continuously exercise arbitrary combinations of expressions, control flow, recursion, structs, arrays, maps, exceptions, and concurrency without manual case-by-case scripting. |
| **SG-2** | **Soundness of Garbage Collection & Heap Layouts** | Precise JIT frame/register root maps, typed container tracing, heap object headers/offsets, cross-thread shared memory, and reclamation pass zero-leak and zero-use-after-free checks even when GC triggers at stress safepoints (`STRESS_GC`). |
| **SG-3** | **Unbounded Composability in Native x86-64 Codegen** | Arbitrary expression nesting depth, >14 live variables, arbitrary call graphs, mutual recursion, and `async function` concurrency operate without register exhaustion collisions, inline code blowup, or unchecked stack bounds. |
| **SG-4** | **Fail-Loud Diagnostic Contract** | Undefined identifiers, invalid assignment syntax, unimplemented AST nodes, unhandled type tags, and runtime traps always produce explicit compile-time errors or catchable runtime exceptions rather than silently succeeding or printing garbage. |
| **SG-5** | **Machine-Checked Assertions & Sanitized CI Gates** | Test runners assert exact expected `stdout`/`stderr` and expected failure codes (not merely `exit_code == 0`) under ASan, LSan, UBSan, and Valgrind inside the 50%-capped Docker sandbox. |
| **SG-6** | **Modular, Auditable Lowering Pipeline** | Code generation is decomposed from a single monolithic file into cleanly testable lowering, register allocation/spilling, machine-code emission, and runtime FFI boundaries while staying 100% zero-dependency C++26. |

---

## 3. Empirical Baseline & Observed Architectural Gaps

Based on direct audit of the codebase (`core/`, `examples/`, `scripts/`) and `examples/verification_report.txt` (261/261 scripts reporting `PASS`), the following baseline behaviors and structural risks directly motivate this plan:

### 3.1 Verification & Runner Gaps
1. **Exit-Code-Only Test Validation (`examples/runExamples.sh`)**:
   - Currently passes any `.nva` script that returns `exit_code == 0`, without asserting expected `stdout` content.
   - As a result, `examples/stdlibtest/stdString/stdString.nva` recorded `PASS` in `examples/verification_report.txt` despite producing completely empty output (because `io.Println` is handled inside `JIT::compileCall` but not in `JIT::compileExpr` when `EXPR_STMT` dispatches `MEMBER_ACCESS` calls).
   - Similarly, `examples/aiModelTest.nva` recorded `PASS` while `model.save(...)` printed `4.94066e-324` (`0x1` bitcast as IEEE-754 `double`) due to type-tag fallthrough in `print`.
2. **Lack of Negative & Fault-Injection Suites**:
   - There is no automated test suite asserting that invalid syntax, No-Underscore Policy violations, undefined variables, division by zero, or unhandled exceptions reject deterministically with non-zero status and diagnostic output.

### 3.2 Native JIT & Codegen Structural Risks (`core/src/jit.cpp`)
1. **Register Exhaustion Without Spilling (`JIT::allocateReg`)**:
   - When all available GPRs are marked in use, `allocateReg()` returns `X64Reg::RAX` as a fallback. Since each `JITValue` consumes two GPRs (`valueReg` and `typeReg`), deeply nested expressions or high live-variable counts (>7 active `JITValue`s) silently alias `RAX` and corrupt intermediate results.
2. **Inline-Only User Call Compilation & Unbounded Recursion Risks (`JIT::compileUserCall`)**:
   - Non-recursive user functions are inlined in full at every call site, risking exponential code growth in deep/diamond call graphs and preventing standalone function values or clean mutual recursion.
   - Self-recursive calls use `jit_return_stack[65536]` without runtime bounds checks in emitted code, and shift `RBP`/`RSP` by an estimated `frameShift`.
3. **Async Function Dispatch Bypass (`compileFuncDecl` vs `compileUserCall`)**:
   - `compileFuncDecl` records `info.isAsync = isAsync`, and runtime helpers (`jit_async_spawn`, `jit_async_spawn_with_arg`, `ThreadPool`) exist, yet `compileUserCall` never inspects `funcInfo.isAsync`. Calling an `async function` executes synchronously inline and returns an integer tag (`0`) rather than `ASYNC_HANDLE` (`10`), causing `await` (`AWAIT_EXPR`) to take the `skip_await` branch. (Observed in `examples/verification_report.txt`: `concurrentStress.nva` Test 4 reported Sequential 589 ms vs Parallel 591 ms.) Only explicit `async.spawn(...)` currently invokes `jit_async_spawn`.
4. **Silent Fallbacks & Undefined Semantics**:
   - **Undefined Identifiers**: `NodeType::IDENTIFIER` lookup misses in `variables` return uninitialized registers instead of emitting a compile error.
   - **Stray Prefix Tokens (`Parser::assignmentOrExprStmt`)**: Expressions such as `let pred = [0.8, 0.1, 0.1]` (seen in `examples/aiModelTest.nva`) parse `let` as a bare `EXPR_STMT` identifier and leave `pred = ...` as the next statement without raising a syntax error.
   - **Struct Field Resolution**: `MEMBER_ACCESS` and `MEMBER_ASSIGN` scan the global `structs` map by field name alone rather than tracking the receiver's struct type, causing silent offset collisions when multiple structs share field names in different positions.
   - **Type Tag Divergences**: `LITERAL_BOOL` emits type tag `0` (`INT`), `STRUCT_INIT` emits type tag `4` (`STRING`), `ASYNC_HANDLE` uses `10` in `jit.cpp` (differing from `docs/spec/type-system.md` and `docs/internals/jit-architecture.md`), and `print`/`write` only branch on tags `0, 4, 6, 5` before falling through to `jit_print_double_no_newline`.
   - **Silent Skips & Stubs**: `default:` branches in `compileStatement` and `compileExpr` silently ignore unsupported nodes, and `http.route`/`http.serve` in `jit.cpp` remain stubbed despite `HTTPServer` existing in `core/stdlib/src/http.cpp`.
5. **Monolithic Compilation Architecture & Disconnected IR**:
   - `core/src/jit.cpp` exceeds 13,000 lines (`JIT::compileExpr` alone spans ~5,640 lines), interleaving AST traversal, x86-64 byte encoding, optimization heuristics, and FFI glue.
   - Existing IR/Optimizer/Evaluator headers (`core/include/ir.hpp`, `core/include/irGenerator.hpp`, `core/src/optimizer.cpp`, `core/include/value.hpp`, `core/include/runtime.hpp`, and `CodeGenerator::generate(const IRFunction&)` in `core/src/codeGen.cpp`) are disconnected from the active JIT execution path.

### 3.3 Garbage Collector Soundness & Reclamation Risks (`core/include/gc.hpp`)
1. **Magic-Header Offset Mismatch in `scanCandidatePointer`**:
   - `jit_alloc_string` and `jit_alloc_array` return payload pointers at `+24` bytes from the object header (`str->data`, `arr->data`), matching `p - 24` in `scanCandidatePointer`.
   - However, `jit_alloc_map` returns `map->entries` (`+24` bytes from `JITMap` start) and `jit_alloc_struct` returns `st->fields` (`+16` bytes from `JITStruct` start), while `scanCandidatePointer` checks for `"MAPS"` (`0x4D415053`) and `"STRU"` (`0x53545255`) at offset `0` from `candidate` (`p - sizeof(GCHeader)`). Consequently, live `JITMap` and `JITStruct` pointers held only on the stack or in registers are not marked during conservative root scanning.
2. **Non-Compacting / Non-Evacuating Arena Retention in `sweep()`**:
   - `youngGen.reset()` and `oldGen.reset()` only trigger if **zero** live objects remain in the entire region. If a single long-lived object remains in `youngGen`, the bump pointer cannot reset, forcing all future allocations into `oldGen` and subsequently into unbounded `overflowRegions`.

---

## 4. Multi-Layer Verification Architecture (Zero-Manual-Enumeration Strategy)

To guarantee arbitrary programmatic correctness without writing separate manual test scripts for every corner case in existence, verification is structured into five automated layers running inside the Docker sandbox.

```text
+-------------------------------------------------------------------------+
|                    Layer 5: Golden & Negative Suite                     |
|      Exact stdout/stderr assertions + expected compile/runtime fails    |
+-------------------------------------------------------------------------+
|                 Layer 4: Combinatorial Torture Matrix                   |
|   Register pressure, loop-opt x control-flow, boundaries, async stress  |
+-------------------------------------------------------------------------+
|                   Layer 3: STRESS_GC Torture Mode                       |
|      Force collectYoung/Full every N=1..4 allocs + ASan + Valgrind      |
+-------------------------------------------------------------------------+
|              Layer 2: Coverage & Grammar-Aware Fuzzing                  |
|       libFuzzer / AFL++ on Lexer, Parser, and JIT (ASan + UBSan)        |
+-------------------------------------------------------------------------+
|           Layer 1: Differential Testing & Program Shrinker              |
|     Random AST/Source Generator -> [Oracle] vs [Native x86-64 JIT]      |
+-------------------------------------------------------------------------+
```

### 4.1 Layer 1: Differential Testing (Random Program Synthesis + Oracle)
Instead of testing fixed known algorithms, synthesize thousands of random, valid, deterministic Nevaarize programs and compare outputs across independent execution modes.

- **Deterministic Program Generator**:
  - Driven by an explicit PRNG seed (`--seed <N>`) for 100% reproducibility.
  - Emits valid programs combining deeply nested arithmetic/boolean/bitwise expressions, mixed int/float promotion, `if`/`elif`/`else`, `while` and `for Range` loops, nested/recursive function calls, arrays (literal, index, push, pop, resize), maps (insert, lookup, tombstone delete, resize), structs, strings, and `try`/`catch`/`finally`/`throw`.
  - Enforces bounded loop iteration guards in generated code so differential runs terminate deterministically.
- **Execution Oracles**:
  - **Primary Oracle (Reference Tree-Walking Evaluator)**: A small, simple, intentionally unoptimized C++26 AST/IR evaluator (completing the `Value` / `RuntimeContext` model) serving as the ground-truth semantic reference.
  - **Secondary Oracle (Unoptimized Safe-Mode JIT)**: A runtime/compile flag (`--jit-no-opt`) that disables GPR/XMM loop pinning, loop unrolling, shadow XMM accumulators, float constant hoisting, and assignment peepholes.
- **Automated Shrinker (Delta Debugging)**:
  - Whenever `stdout` or `exit_code` diverges between Oracle and Native JIT, an automated shrinker removes statements/sub-expressions while preserving the divergence until a minimal 5-15 line reproducer is saved as a permanent regression test.

### 4.2 Layer 2: Coverage-Guided & Grammar-Aware Fuzzing (`libFuzzer` / AFL++)
Use Clang's built-in fuzzing and sanitizer toolchain (`-fsanitize=fuzzer,address,undefined`) inside the Docker sandbox:

- **Frontend Fuzz Target (`fuzz_frontend.cpp`)**:
  - Feeds arbitrary byte buffers into `Lexer::tokenize()`, `Parser::parse()`, and `GrammarChecker::analyzeSource()`.
  - Contract: Zero crashes, zero hangs/infinite parser loops, zero ASan/UBSan violations, and zero memory leaks on any arbitrary byte sequence.
- **JIT Backend Fuzz Target (`fuzz_jit.cpp`)**:
  - Uses grammar-aware/structure-aware mutation to build syntactically valid ASTs and executes `JIT::compile()` + `JIT::execute()` under a strict timeout (`alarm()` / watchdog) and Docker memory cap.
  - Contract: No misaligned `call` crashes, no out-of-bounds `CodeBuffer` writes, no unhandled C++ exceptions escaping `JITExecutionGuard`, and clean `SIGSEGV`/`SIGFPE` trap recovery.

### 4.3 Layer 3: `STRESS_GC` Torture Mode
Expose hidden GC pointer-lifetime, root-scanning, and reallocation bugs immediately:

- Add a compile-time macro `-DNEVAARIZE_STRESS_GC` (or configurable interval `NEVAARIZE_GC_STRESS_INTERVAL=1`) inside `GarbageCollector::allocate()` (`core/include/gc.hpp`).
- When active, trigger `collectYoung()` (and `collectFull()` periodically) on every 1 to 4 heap allocations whenever `!isGCLocked()`.
- Run the entire regression suite, differential fuzzer batch, and `concurrentStress.nva` under `STRESS_GC` combined with ASan/LSan and Valgrind (`./scripts/test.sh asan` and `./scripts/test.sh valgrind`).
- Any missing GC root, stale pointer across `jit_array_push_typed` / `jit_map_resize`, or header offset mismatch fails immediately instead of hiding behind the default 4096-allocation threshold.

### 4.4 Layer 4: Combinatorial Property & Micro-Semantics Torture Matrix
Systematically test orthogonal feature interactions that cause compiler miscompilations:

1. **Register Pressure & Spill Stress**:
   - Deeply nested expressions (`depth >= 20`) with binary ops, calls, array indexing, and struct field reads mixed in a single statement.
   - Functions with >16 concurrently live local variables modified across branches and calls.
   - Verify caller-saved (`RAX, RCX, RDX, RSI, RDI, R8..R11`) and callee-saved (`RBX, R12..R15`) registers, plus `XMM0..XMM7`, are never clobbered across native/user calls.
2. **Loop Optimization x Control-Flow Interaction Matrix**:
   - `while` and `for Range` loops containing: early `return`, `throw` caught outside vs inside the loop, nested loops (depth >= 3), user/stdlib calls, array/map mutations, reassignment of the loop upper-bound variable mid-loop, and variable type changes (e.g., `int` -> `float` -> `string`) inside loop bodies.
   - Verify 4x loop unrolling (`UNROLL_FACTOR = 4`) and shadow XMM accumulator merging produce identical results for loop iteration counts `N = 0, 1, 2, 3, 4, 5, 7, 8, 9` (remainder/edge counts).
3. **Numeric, Memory, & Boundary Edge Cases**:
   - Signed integer division traps: `INT64_MIN / -1`, `INT64_MIN % -1`, `x / 0`, `x % 0` (`SIGFPE` recovery inside `try/catch` and uncaught).
   - Float edge cases: `NaN` comparisons, `+0.0` vs `-0.0`, `Inf`, subnormals, large integer-to-float conversions.
   - Collection edge cases: empty array/map/string operations, negative/OOB indexing, 0-field and 32+-field structs, map growth + high-tombstone density rehash, string concatenation around buffer growth thresholds and UTF-8 / embedded `\0` bytes.
   - Deep recursion boundaries: verify graceful stack-overflow exception handling rather than `jit_return_stack` buffer overrun or silent process abort.
4. **Cross-Thread Async & Shared-Heap Concurrency**:
   - High fan-out `async function` calls returning primitives, strings, nested arrays, maps, and structs.
   - Exceptions (`throw` and hardware faults like `x / 0`) inside async workers propagated cleanly across `await` into caller `try/catch/finally`.
   - Simultaneous GC cycles across worker threads verifying complete `thread_local jitGC` isolation and `SharedMemoryRegion` safety.

### 4.5 Layer 5: Machine-Checked Golden Output & Negative Assertion Suite
Upgrade verification scripts so silent corruption or no-ops can never be marked `PASS`:

- **Golden Assertion Runner**: Compare exact normalized `stdout` and `exit_code` against `.expected` golden files (or inline `// EXPECT:` / `// EXPECT_ERR:` directives).
- **Negative Test Suite**: Dedicated `.nva` tests that **must fail** with specific diagnostics and non-zero exit codes:
  - Lexer errors (underscores in identifiers, unterminated strings, invalid numbers).
  - Parser errors (`let x = 1`, malformed blocks, missing delimiters).
  - Semantic/Compiler errors (undefined variables, duplicate declarations if disallowed, invalid arity, invalid assignment targets).
  - Uncaught runtime exceptions (`throw`, division by zero, OOB/null trap).

---

## 5. Phased Implementation & Hardening Roadmap

All work executes on branch `devv` in atomic increments verified inside the Docker sandbox.

### Phase 0: Immediate Correctness & Safety Guardrails
1. **Fix GC Header Offset Scanning (`core/include/gc.hpp`)**:
   - Correct `scanCandidatePointer` so `JITMap` (`p - 24`) and `JITStruct` (`p - 16`) resolve their magic headers (`0x4D415053` and `0x53545255`) and mark interior references accurately.
2. **Add `STRESS_GC` Instrumentation (`core/include/gc.hpp`, `Makefile`, `scripts/test.sh`)**:
   - Add `-DNEVAARIZE_STRESS_GC` build target and `./scripts/test.sh stress-gc` subcommand.
3. **Eliminate Silent Compile/Runtime Fallbacks (`core/src/parser.cpp`, `core/src/jit.cpp`)**:
   - Reject undefined variable reads at compile time rather than returning uninitialized registers.
   - Reject stray tokens in `Parser::assignmentOrExprStmt` (fix `let x = ...` silently passing).
   - Throw explicit compile errors on `default:` unhandled AST node types in `compileStatement` / `compileExpr`.
   - Route `io.Println` / `io.Write` consistently in both `compileCall` and `compileExpr`.
4. **Unify Runtime Type Tags & `print` Dispatch (`core/src/jit.cpp`, `docs/spec/type-system.md`)**:
   - Ensure consistent type tag IDs across `LITERAL_BOOL`, `LITERAL_NIL`, `STRUCT_INIT`, `ASYNC_HANDLE`, and native FFI returns, and add explicit branches in `print`/`write`/`jit_string_concat_dynamic` so non-float tags never fall through to float printing.

### Phase 1: Automated Verification & Fuzzing Infrastructure
1. **Golden & Negative Test Harness (`tests/` + `scripts/test.sh`)**:
   - Build a deterministic runner validating `stdout`, `stderr`, and exit status for positive and negative `.nva` specs.
   - Audit and fix existing examples flagged by golden verification (such as `stdString.nva` and `aiModelTest.nva`).
2. **Combinatorial Micro-Semantics Suite (`tests/torture/`)**:
   - Add automated suites covering register pressure, loop-unrolling edge counts, `try/catch/finally` unwinding, `SIGFPE`/`SIGSEGV` recovery, and numeric/collection boundaries.
3. **Differential Test Harness + Shrinker (`tests/differential/`)**:
   - Implement `--jit-no-opt` safe-mode flag and/or Reference Evaluator oracle, a seeded random program generator, and an automated minimizer script integrated into `./scripts/test.sh diff`.
4. **Sanitized Fuzz Targets (`tests/fuzz/`)**:
   - Add `libFuzzer` harnesses for Frontend (`Lexer` + `Parser`) and Backend (`JIT`) under ASan/UBSan.

### Phase 2: Unbounded Native Scalability (Zero External Dependencies)
1. **Register Spilling in `JIT::allocateReg()`**:
   - Replace `return X64Reg::RAX;` fallback with deterministic stack-slot spilling/reloading so arbitrary expression complexity works safely.
2. **Standalone Compiled Functions & True `async function` Dispatch**:
   - Transition user functions from per-call-site inlining to compiled native x86-64 subroutines with standard stack frames, explicit stack-depth guard checks (replacing unchecked `jit_return_stack[65536]`), and proper `ThreadPool` dispatch when `funcInfo.isAsync` is true.
   - Implement real `HTTPServer` bindings for `http` stdlib or clearly gate unsupported stubs.
3. **Struct Type Tracking**:
   - Track struct type metadata on variables/values so `MEMBER_ACCESS` and `MEMBER_ASSIGN` resolve exact per-struct field offsets without cross-struct collisions.
4. **Scalable Heap Reclamation in `GarbageCollector`**:
   - Upgrade young/old sweep behavior (e.g., copying/evacuating surviving young objects to old generation with free-list reuse in old generation) so long-running programs with mixed object lifetimes reclaim memory without leaking into overflow arenas.

### Phase 3: Modular Lowering & IR Pipeline Integration
1. **Decompose `core/src/jit.cpp`**:
   - Split the 13,000-line monolith into focused C++26 modules matching `core/include/`: AST lowering, register allocation/spilling, x86-64 instruction encoding, GC/exception runtime bridges, and stdlib FFI adapters.
2. **Wire Clean AST -> IR -> Optimization -> x86-64 Native Backend**:
   - Connect and complete `IRModule` / `Optimizer` (`core/include/ir.hpp`, `core/src/optimizer.cpp`) with the native x86-64 `CodeGenerator`, enabling verifiable IR-level constant folding, dead-code elimination, strength reduction, and loop optimization tested against an IR interpreter oracle.

---

## 6. Execution Workflow & Acceptance Gates

Every change to the compiler, standard library, or runtime must clear all gates inside the 50% resource-capped Docker sandbox before merging:

1. **Clean Build Gate**: Compiles cleanly with `-std=c++26 -Wall -Wextra -Wpedantic` (zero compiler warnings).
2. **Golden & Negative Regression Gate**: `./scripts/test.sh` passes 100% of positive golden assertions and negative error-contract tests.
3. **Memory & GC Torture Gate**: `./scripts/test.sh stress-gc` and `./scripts/test.sh asan` + `./scripts/test.sh valgrind` complete with zero leaks, zero invalid reads/writes, and zero undefined behavior.
4. **Differential & Fuzzing Gate**: Minimum 10,000 seeded random programs pass differential comparison between Oracle and Optimized Native JIT with zero mismatches, and fuzz targets run clean under ASan/UBSan.
5. **Performance Regression Guard**: `languagebench/runComparison.sh` and `examples/benchmarks/benchmark.nva` confirm no unintended regressions in hot-loop code generation.
