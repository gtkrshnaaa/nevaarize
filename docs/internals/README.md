# Nevaarize Runtime Internals & Contributor Guide

## Overview

This directory contains technical documentation describing the architecture, execution engine, compiler pipeline, and garbage collector of the Nevaarize programming language runtime.

All work in this repository is governed by [Absolute Development Principles](./development-principles.md). These rules are absolute and may only be changed by [@gtkrshnaaa](https://github.com/gtkrshnaaa) through a direct manual edit to that document.

## Table of Contents

- [Absolute Development Principles](./development-principles.md): Non-negotiable rules for Linux x86-64 targeting, frozen syntax, highest speed and lowest resource use, zero external dependencies, and current C++ standards; changeable only by `@gtkrshnaaa` through direct manual edit.
- [No External Extensions Policy](./no-external-extensions.md): Zero-`dlopen` stance and pure `.nva` driver/library model built on `import stdlib baremetal as bm` and G005/G006 static types.
- [Framework-Agnostic Core Policy (Mandatory)](./framework-agnostic-core.md): Strict ban on framework-specific names, folder layouts (e.g., `engine/cli/`, `cli/`), or template/ORM rules inside `core/` and `core/stdlib/`, with real reverted anti-pattern examples.
- [Runtime Contract](./runtime-contract.md): Frozen observable semantics for scalar operations, strings, collections, exceptions, async, GC rooting, resource limits, and verification obligations on Linux x86-64.
- [Engine Stability Contract](./stability-contract.md): Definition of engine stability, engine-fault classification, clustered proof gate, and current stability evidence.
- [Core Soundness and Stability Model](./soundness-model.md): Semi-formal soundness/stability state model, invariants, proof obligations, and executable model-checker mapping.
- [Security Model and Deployment Boundaries](../SECURITY.md): Canonical threat model, trust boundaries, residual risks, deployment checklist, and verification mapping for the Linux x86-64 runtime and reference services.
- [Production Backend Guide](./backend-guide.md): Deployment contract for resilient backend services, TLS reverse-proxy boundary, limits, graceful shutdown, observability, and security checklist.
- [JIT Architecture & Stack Conventions](./jit-architecture.md): Deep dive into x86-64 machine code generation, dual-word stack frames, register allocation, hardware trap recovery, and precise JIT frame/register GC root maps.
- [Verification, Hardening & Backend Readiness Status](./testing-and-hardening-plan.md): Current verified baseline, completed runtime/backend milestones, verification commands, and optional remaining roadmap.
- [Language Grammar & Lexical Specification](../spec/grammar-syntax.md): Lexical conventions, operator precedence, and statement grammar rules.
- [Type System & Heap Object Layouts](../spec/type-system.md): In-memory representations of numbers, strings, arrays, maps, and structures.
- [Concurrency & Thread Safety Model](../spec/concurrency.md): Thread pools, async tasks, and cross-thread heap isolation.

---

## Contributor Guide

### 1. Build and Test Prerequisites

All development workflows and tests must be executed inside the containerized Docker sandbox to guarantee environment reproducibility:

```bash
# Execute quarantine test suite
./scripts/test.sh quarantine

# Execute full test suite
./scripts/test.sh all

# Run terminal docs, validator, orchestrator, and sandbox gates
./scripts/test.sh docs
./scripts/test.sh validator
./scripts/test.sh orchestrator
./scripts/test.sh sandbox
./scripts/test.sh stdlib
./scripts/test.sh product

# Build native compiler binary
./scripts/test.sh build
```

The terminal documentation guide is available from the built binary with `./bin/nevaarize docs` (or `guide`). Its embedded content lives in `core/src/docs*.cpp` and is verified by `tests/docs/run_docs_tests.py`.

### 2. Code Organization

- `core/include/`: C++26 header definitions for lexer, parser, AST, JIT compiler, code generator, and GC.
- `core/src/`: Core implementation files (`main.cpp`, `lexer.cpp`, `parser.cpp`, `grammar*.cpp`, `evaluator.cpp`, `irGenerator.cpp`, `optimizer.cpp`, `codeGen.cpp`, `docs*.cpp`). The JIT backend lives in `core/src/jit/` (`jit_compiler.cpp`, `jit_expr.cpp`, `jit_stmt.cpp`, `jit_runtime.cpp`, `jit_stdlib_bridge.cpp`, `jit_system_bridge.cpp`, `jit_crypto_bridge.cpp`, `jit_orchestrator_bridge.cpp`); the garbage collector is header-only in `core/include/gc.hpp`.
- `core/stdlib/`: Native C++ implementations of the standard library modules (`ai.cpp`, `math.cpp`, `time.cpp`, `io.cpp`, `http.cpp`, `http_client.cpp`, `json.cpp`, `csv.cpp`, `claw.cpp`, `string.cpp`, `crypto.cpp`, `buffer.cpp`, `harness.cpp`, `net.cpp`, `sync.cpp`, `system.cpp`, `orchestrator.cpp`, `orchestrator_io.cpp`, and the dependency-free `resolver*.cpp` hostname resolver). The `async` module methods dispatch through the JIT task runtime and evaluator helpers.
- `docs/`: Comprehensive language specification, standard library manuals, and internal architecture guides.
- `tests/`: Automated verification suites. `tests/golden/`, `tests/negative/`, and `tests/torture/` hold `EXPECT_EXACT_OUT` cases driven by `tests/runner.nva`; `tests/differential/` holds the seeded cross-engine differential runner; `tests/adversarial/` holds boundary matrices and full-corpus stress runners; `tests/invariants/` holds mechanical GC and codegen invariant harnesses; `tests/docs/`, `tests/validator/`, `tests/orchestrator/`, `tests/sandbox/`, `tests/stdlib/`, and `tests/product/` hold terminal docs, syntax validator, process supervision, capability/process sandbox, production stdlib expansion, and durable job API product gates.

### 3. JIT Contribution Guidelines

When adding new operations or standard library bridges to the JIT engine:

1. **Maintain 16-Byte Stack Alignment**: The System V AMD64 ABI requires `RSP` to be 16-byte aligned before any `call` instruction.
2. **Preserve Dual-Word Stack Representation**: Always keep the 64-bit value at `[rbp - offset]` and the 64-bit type tag at `[rbp - offset + 8]`.
3. **Register FFI Bridges via `JITExecutionGuard`**: Protect standard library functions from bypassing C++ destructors on unexpected hardware faults.
4. **Register GC Roots**: When allocating heap memory in JIT runtime bridges, ensure pointers are protected by explicit root handles (`RootHandle`/`RootSet`) or a scoped GC lock. Runtime helpers defer collection via `JITExecutionGuard`; collection happens at JIT safepoints using precise frame and register root maps.
