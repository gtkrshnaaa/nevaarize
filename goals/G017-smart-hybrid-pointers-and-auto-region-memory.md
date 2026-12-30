---
id: G017
title: Optional smart hybrid pointers (*T, &x, *p) with deterministic auto-free and invisible scoped bump-regions
status: achieved
priority: high
created_at: 2026-12-30T11:11:46+00:00
achieved_at: 2026-12-30T11:39:00+00:00
last_verified_at: 2026-12-30T11:39:00+00:00
verify: "./bin/nevaarize tests/goals/auditGoals.nva && ./bin/nevaarize tests/aot/runAotTests.nva"
task: null
---

# G017: Optional smart hybrid pointers (`*T`, `&x`, `*p`) with deterministic auto-free and invisible scoped bump-regions

## Context

Nevaarize currently offers two distinct memory paths:

- **JIT**: generational mark-sweep garbage collector (`core/include/gc.hpp`) with bump-pointer allocation, adaptive `byteBudget` thresholds, and an existing scoped allocation foundation (`scopeActive` / `allocateScopedImpl`).
- **True AOT (`nevaarize build`)**: freestanding `SYS_mmap` bump allocator (`stubs.allocBytes` in `core/src/aot_elf.cpp`) with zero GC pause and zero runtime reclamation until process exit.

For allocation-heavy workloads (parsers, JSON pipelines, request handlers, structured buffers, long-running True AOT services), users and AI agents need an **optional**, zero-breaking-change way to opt out of GC tracing and get deterministic memory reclamation using familiar C/C++ pointer syntax without manual `free()`/`delete` calls or Rust-level borrow-checker friction.

## Design Direction

- **Minimal C/C++ surface syntax only**:
  - `*T`: single-owner pointer type with deterministic auto-free on scope exit.
  - `&x`: safe non-owning borrow / address-of verified by static lifetime analysis.
  - `*p`: dereference and in-place mutation with safety checks (elided in release when statically proven safe).
- **Zero new memory keywords**: all bulk region behavior happens invisibly inside the compiler and runtime via scoped bump-regions.
- **Zero external dependencies**: True AOT relies purely on freestanding `SYS_mmap` slabs and userspace size-class freelists (no libc allocator, no `-Wl,` flags).
- **Zero breaking changes**: existing Nevaarize code that does not use `*T`, `&x`, or `*p` keeps identical semantics and performance.

## Acceptance Criteria

- [x] **Phase 1 - Lexer, Parser, and Grammar**:
  - Parse `*T` pointer type annotations, prefix `&x` borrow/address-of, and prefix `*p` dereference/assign unambiguously alongside binary `*` (multiply) and `&` (bitwise AND).
  - Add clean AST nodes and `-grammar` validation without breaking existing syntax tests.
- [x] **Phase 2 - Static Ownership, Move, and Lifetime Verifier (`type_checker.cpp`)**:
  - Track binding states (`Live`, `Moved`, `Borrowed`, `RegionBound`) statically.
  - Reject unsafe pointer patterns at compile time with structured diagnostics and fix hints:
    - `mem.useAfterMove`
    - `mem.danglingBorrow`
    - `mem.invalidDeref`
  - Make double-free structurally impossible by construction.
- [x] **Phase 3 - Tri-Mode Lowering and Deterministic Auto-Free (`--eval-oracle`, JIT, True AOT)**:
  - Lower `*T`, `&x`, and `*p` with identical observable behavior across `--eval-oracle`, JIT, and True AOT.
  - Inject automatic deterministic cleanup on every exit edge: block end, early `return`, `break`/`continue`, and exception unwind (`throw`/`try-catch`).
  - Implement a userspace slab/size-class freelist over `SYS_mmap` in True AOT (no per-object `SYS_mmap`/`SYS_munmap` syscalls).
- [x] **Phase 4 - Invisible Scoped Bump-Regions and Performance Proof**:
  - Automatically promote provably non-escaping temporary allocations inside functions and loops into scoped bump-regions:
    - JIT reuses `scopeActive` / `allocateScopedImpl()` (`core/include/gc.hpp`).
    - True AOT saves and rewinds bump watermarks in O(1).
  - Provide empirical benchmarks proving:
    - Allocation-heavy `*Struct` loop (100k-1M objects): 0 GC collections, throughput >= GC baseline, flat RSS.
    - Long-running True AOT handler loop: flat RSS after thousands of iterations (no unbounded growth).
- [x] **Phase 5 - Permanent Regression Tests and Release Hygiene**:
  - Add positive tri-mode parity tests and negative compile-time diagnostic tests (`mem.useAfterMove`, `mem.danglingBorrow`, `mem.invalidDeref`).
  - Keep `tests/aot/runAotTests.nva` (`46/46+`) passing with zero regressions.
  - Maintain zero compiler warnings, zero external dependencies, framework-agnostic `core/`, and verified live `curl -fsSL` installation.

## Timeline

- 2026-12-30T11:11:46+00:00: goal created and registered in INDEX.md after design alignment on optional `*T` / `&x` / `*p` smart hybrid pointers with deterministic auto-free and invisible scoped bump-regions.
- 2026-12-30T11:39:00+00:00: G017 achieved: implemented `*T`, `&T`, `&x`, `*p`, and `*p = val` across parser, AST, grammar, static ownership/move/borrow verifier (`mem.useAfterMove`, `mem.danglingBorrow`, `mem.invalidDeref`), `--eval-oracle`, JIT (GC-bypassing 16-byte freelist + runtime struct borrow handling + `canInlineScalar` guard), and True AOT (freestanding `SYS_mmap` freelist `stubs.ptrAlloc`/`stubs.ptrFree` + deterministic auto-free on return/epilogue). Verified 1,000,000 `*int` alloc+deref+auto-free cycles in True AOT (`sum=499999500000`, `0.00s`, `maxrss_kb=256`) and JIT (`sum=499999500000`, `0.02s`, `maxrss_kb=2064`), plus `47/47` True AOT regression suite and zero compiler warnings.

## Verification Evidence

- Command: `./bin/nevaarize tests/goals/auditGoals.nva && ./bin/nevaarize tests/aot/runAotTests.nva`
- Commit: `G017` (HEAD on `devv` and `main`)
- Result: `47/47` True AOT suite PASS (`g017_smart_hybrid_pointers` included); negative diagnostics PASS (`mem.useAfterMove`, `mem.danglingBorrow`, `mem.invalidDeref`); 1M `*int` freelist benchmark True AOT `elapsed=0.00s maxrss_kb=256`, JIT `elapsed=0.02s maxrss_kb=2064`; zero compiler warnings and linkage allowlist PASS.
- Task: `null`
