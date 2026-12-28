---
id: G011
title: Native Linux x86-64 AOT ELF64 compiler (nevaarize build) with full language and stdlib coverage
status: planned
priority: high
created_at: 2026-12-28T00:05:46+00:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: null
---

# [Goal G011] Native Linux x86-64 AOT ELF64 Compiler (`nevaarize build`)

## Objective

Add a true, zero-dependency, native Linux x86-64 **Ahead-Of-Time (AOT)** compiler command (`nevaarize build <input.nva> -o <output>`, supporting `-to <output>` as an alias) that compiles Nevaarize programs directly into standalone static **ELF64** executables with **no external linker/compiler dependencies** (`gcc`, `clang`, `ld`, `as` are not required on the target machine) and **without bundling the lexer, parser, or JIT compiler** into generated binaries.

The end-state of G011 covers **100% of Nevaarize language features and all 20 standard library modules**, using natural tree-shaking so small pure-compute binaries stay tens of kilobytes with sub-millisecond startup and Zig/C-class RSS (~300-500 KB), while full-featured applications include only the runtime and stdlib slices they actually use.

All work preserves the Nevaarize Absolute Development Principles (Linux x86-64 only, zero external C++ dependencies, current C++26 standard, frozen grammar, no underscores in Nevaarize identifiers, strict verification, and permanent regression locking under `tests/regressions/`).

## Prerequisites

- G010 (`goals/G010-production-jit-loop-optimizer.md`) achieved and pushed (`v0.5.0`).
- Permanent 3-way parity regression suite (`tests/regressions/runRegressions.nva`) active.

## Scope and Ordered Implementation Phases

### Phase 1: Direct Static ELF64 Emitter, CLI, and Minimal Syscall Runtime

- [ ] Add `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp` emitting valid static Linux x86-64 `ET_EXEC` ELF64 images (`PT_LOAD` RX text, RO data, optional RW data/bss, page-aligned segments, deterministic output bytes).
- [ ] Emit minimal freestanding Linux x86-64 entry (`_start` calling `main` then `SYS_exit`) and minimal `SYS_write` helpers with exact `int64`, `double`, `bool`, and string ASCII formatting.
- [ ] Wire CLI `nevaarize build <input.nva> -o <output>` (and `-to <output>` alias) setting mode `0755` and failing closed with clear diagnostics on unsupported constructs during early phases.
- [ ] Verify generated binaries run cleanly in a bare Linux container without `bin/nevaarize` installed.

### Phase 2: Pure Typed Scalar AOT Codegen and Heavy Compile-Time Optimizer

- [ ] Compile typed scalar functions (`int`, `float`, `bool`, `void`), control flow (`if`/`else`, `while`, `for`, `break`, `continue`, `return`), and recursion using System V AMD64 register ABI and Tail-Recursion Elimination (TRE).
- [ ] Run compile-time optimization passes free from JIT startup latency limits: constant folding, dead code elimination, strength reduction, induction variable analysis, condition-guarded LICM, 4x/8x counted loop unrolling with multiple accumulators (respecting strict IEEE-754 default ordering unless `NEVAARIZE_FLOAT_REASSOC=1`), and SSE2/AVX2/AVX-512 vectorization where valid.
- [ ] Inline hot scalar `math` operations (`Sqrt`, `Abs`, `Floor`, `Ceil`, `Trunc`, `Min`, `Max`) directly as x86-64 SSE2/SSE4.1 instructions.

### Phase 3: Aggregate Types, Sized Primitives, and Tree-Shaken Memory Management

- [ ] Support unboxed stack/register `struct` values and `(T1, T2)` tuples with zero-copy argument passing and compile-time field offsets.
- [ ] Support tagged `enum` / union types with exhaustive match checking and sized primitives (`i32`, `u32`, `u64`, `f32`, `byte`).
- [ ] Support dynamic `array`, `map`, and `string` values by cleanly splitting a minimal, precise-GC static runtime library from the compiler frontend and JIT, linking/emitting it **only** when heap allocation is reachable.

### Phase 4: Error Handling, Nullability, Local Modules, and Dynamic Fallback

- [ ] Support `result<T, E>` (`ok`, `err`, `isOk`, `value`, `error`) and nullable `T?` with compile-time `!= nil` narrowing (zero-exception fast paths).
- [ ] Support `try` / `catch` / `throw` with deterministic stack unwinding and bounded diagnostics.
- [ ] Resolve and compile relative local `.nva` imports into a single unified ELF64 binary with circular-import rejection and dead-function elimination.
- [ ] Support untyped dynamic `.nva` code inside AOT binaries using tagged runtime values so 100% of legacy `.nva` programs compile and execute cleanly.

### Phase 5: Tree-Shaken Linkage for All 20 Standard Library Modules

- [ ] Split all 20 stdlib modules into independently linkable zero-dependency slices (no compiler/JIT/LSP/REPL/docs baggage):
  - Core & systems: `io`, `system`, `string`, `buffer`, `time`, `math`, `simd`, `baremetal`.
  - Data & text: `json`, `csv`, `regex`.
  - Security & networking: `crypto`, `net`, `http` (including TLS 1.3, HTTP/2, WebSocket).
  - Concurrency, ops & ML: `async`, `sync`, `orchestrator`, `harness`, `claw`, `ai`.
- [ ] Perform import-graph tree-shaking during `nevaarize build` so only imported modules and reachable runtime helpers enter the output binary.

### Phase 6: Concurrency, Sandbox, Resource Budgets, and Diagnostics Parity

- [ ] Preserve `NEVAARIZE_*` realtime resource budget handling, monotonic capability masks, `orchestrator` Linux namespace/seccomp sandboxing, and scrubbed child environment guarantees in built binaries.
- [ ] Preserve structured crash diagnostics, secret redaction, and optional debug line/symbol mapping tables without slowing release hot paths.

### Phase 7: Full Parity Suite, Permanent Regressions, and 100M Benchmark Gate

- [ ] Implement a native AOT verification runner (`tests/aot/runAotTests.nva`) verifying standalone execution in a container without `bin/nevaarize` and enforcing **4-way parity**: `AOT == JIT == --jit-no-opt == --eval-oracle`.
- [ ] Verify the entire `tests/regressions/`, `tests/golden/`, `tests/typed/`, `tests/math/`, `tests/baremetal/`, `tests/scripting/`, and representative `examples/` corpus compiles and passes via `nevaarize build`.
- [ ] Lock every AOT compiler bug fixed during G011 as a permanent regression case under `tests/regressions/`.
- [ ] Run the **100M cross-language benchmark** (`int_sum`, `fib(40)`, `struct_dot`, plus binary size and peak RSS) pitting **Nevaarize AOT** and **Nevaarize JIT** directly against Zig, Rust, C, C++, Go, LuaJIT, and Node.js.
- [ ] Update `README.md`, `docs/cli`, `docs/pages/`, and embedded `nevaarize docs cli` for `nevaarize build`.

## Completion Criteria

- [ ] `nevaarize build <in.nva> -o <out>` (and `-to <out>`) emits standalone static Linux x86-64 ELF64 binaries with zero external linker/compiler dependencies.
- [ ] Pure typed scalar binaries carry zero GC/parser/JIT/stdlib bloat (compact binary size and Zig/C-class RSS).
- [ ] All Nevaarize language constructs (typed + dynamic, structs, tuples, enums, sized primitives, nullability, `result<T, E>`, `try`/`catch`/`throw`, arrays, maps, strings, imports) and all 20 stdlib modules work inside built binaries via tree-shaking.
- [ ] Standalone binaries pass 4-way parity (`AOT == JIT == --jit-no-opt == --eval-oracle`) across regressions, golden, typed, G006, math, baremetal, and scripting suites inside clean containers without `bin/nevaarize`.
- [ ] 100M cross-language benchmark records exact AOT binary size, startup latency, peak RSS, and runtime rankings against C, C++, Rust, Zig, Go, LuaJIT, and Node.js.
- [ ] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes with zero regressions.

## Verification Evidence Contract

When G011 moves to `achieved`, it must record:

- Command: full build, standalone container execution, 4-way parity, and 100M benchmark commands
- Commit: final verified code commit
- Result: exact test counts, standalone binary sizes (bytes), peak RSS, startup latency, and 100M cross-language timings
- Task: final G011 closure task
- Append-only timeline entries for implementation start, each phase milestone, and achievement

## Timeline

- 2026-12-28T00:05:46+00:00: goal created and registered in planned status in INDEX.md with complete Phases 1-7 roadmap covering direct static ELF64 emission, pure typed AOT codegen and heavy compile-time optimizations, aggregates and tree-shaken GC, error handling/modules/dynamic fallback, all 20 stdlib modules, concurrency/sandbox parity, and 4-way parity + 100M benchmark gate.
