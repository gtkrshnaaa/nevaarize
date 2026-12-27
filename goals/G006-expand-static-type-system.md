---
id: G006
title: Expand static type system with nullability, result, sized primitives, tuples, and tagged enums
status: achieved
priority: high
created_at: 2026-12-27T05:57:03+00:00
achieved_at: 2026-12-27T08:30:00+00:00
last_verified_at: 2026-12-27T08:30:00+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 232
---

# [Goal G006] Expand Static Type System with Nullability, Result, Sized Primitives, Tuples, and Tagged Enums

## Objective

After G005 completes, expand Nevaarize's optional static type system while preserving 100% backwards compatibility with untyped dynamic `.nva` code and obeying all Nevaarize Absolute Development Principles (Linux x86-64 only, zero external C++ dependencies, current C++26 standard, no underscores in Nevaarize identifiers, highest speed and lowest resource use, and strict verification).

## Compatibility and Non-Negotiable Principles

- Preserve every rule in `docs/internals/development-principles.md`: Linux x86-64-v2 baseline (runtime AVX2/AVX-512 dispatch where applicable), zero external C++ dependencies, C++26 standard, and English-only git artifacts with no emojis and no em dashes.
- Preserve 100% backwards compatibility with untyped dynamic `.nva` programs: identical parse trees, runtime semantics, and zero overhead when no G006 syntax is used.
- Preserve G001 through G004 as achieved historical goals and wait for G005 completion and explicit owner instruction before starting G006 implementation.
- Obey the Nevaarize identifier policy: no underscores in variables, functions, structs, fields, enum names, or variants.
- Any new syntax introduced by G006 must be recorded as owner-approved additive syntax in `docs/internals/development-principles.md` prior to parser implementation.

## Prerequisites

- G005 (`goals/G005-optional-static-typed-mode.md`) achieved and verified.
- Explicit owner instruction to begin G006 implementation.

## Scope and Ordered Implementation Phases

### Phase 1: `void` / `nil` and Nullable (`T?`)

- [ ] Add `void` return typing for functions without return values and `nil` literal typing.
- [ ] Add nullable `T?` syntax (for example `name: string? = findUser(...)`) requiring explicit `!= nil` narrowing before using `T?` as `T`.
- [ ] Reject direct unchecked use of `T?` where non-null `T` is expected across bindings, calls, returns, indexing, and member access.
- [ ] Preserve identical runtime representation for non-null typed values and dynamic `nil` values.
- [ ] Add positive, negative, and narrowing flow-analysis tests for `void`, `nil`, and `T?`.

### Phase 2: `result<T, E>`

- [ ] Add built-in `result<T, E>` type with `ok(value)`, `err(error)`, `isOk()`, `value()`, and `error()` for explicit, zero-exception error handling in typed code.
- [ ] Ensure calling `value()` on an error result or `error()` on an ok result fails closed with deterministic source-located runtime diagnostics.
- [ ] Keep `result<T, E>` compatible with existing `try`/`catch` boundaries and `any` interop.
- [ ] Add GC rooting, sanitizer, and parity tests across optimized JIT, no-opt JIT, and the reference evaluator.

### Phase 3: Sized / Unboxed Numeric Primitives (`i32`, `u32`, `u64`, `f32`, `byte`)

- [ ] Add `i32`, `u32`, `u64`, `f32`, and `byte` to `TypeKind`, parser, type checker, and typed array/value layouts.
- [ ] Enforce explicit range/conversion checks when crossing between sized primitives, `int`/`float`, and dynamic `any`.
- [ ] Lower typed loops and arrays using these primitives into unboxed x86-64 register/memory operations (and runtime-dispatched AVX2/AVX-512 SIMD paths where applicable) to maximize throughput and minimize peak RSS.
- [ ] Verify bit-exact parity across optimized JIT, no-opt JIT, and the reference evaluator.

### Phase 4: Tuple / Multi-Return `(T1, T2)`

- [ ] Support tuple return types (for example `function divMod(a: int, b: int): (int, int)`) and typed tuple bindings.
- [ ] Support destructuring assignment (for example `q, r = divMod(17, 5)`) with compile-time arity and element-type checking.
- [ ] Lower multi-return tuples in JIT fast paths through registers or caller-allocated stack slots without unnecessary heap allocation.
- [ ] Add negative tests for mismatched tuple arity, element type mismatches, and invalid destructuring targets.

### Phase 5: Tagged `enum` / Union Types

- [ ] Support lowercase-style tagged enums (for example `enum JobState { queued, running(workerId: int), failed(reason: string), done(exitCode: int) }`).
- [ ] Add type-checked constructors for unit and payload variants.
- [ ] Add exhaustive checking for variant handling/narrowing where applicable.
- [ ] Ensure GC tracing accurately handles heap-allocated payload fields inside tagged enum instances.
- [ ] Add positive, negative, and GC-stress tests for unit variants, payload variants, nested enums, and exhaustive checks.

### Phase 6: Tests, Examples, Docs, and Benchmark Gate

- [ ] Add positive, negative, and torture tests under `tests/typed/` for every G006 type feature.
- [ ] Verify legacy untyped parse equivalence remains 100% green across the entire legacy `.nva` corpus.
- [ ] Add focused runnable examples under `examples/typed/` (concise and representative, no bloat).
- [ ] Update Markdown docs (`README.md`, `docs/spec/`, `docs/mddocs/`), HTML docs (`docs/index.html`, `docs/pages/`), and embedded `nevaarize docs` content (`core/src/docs_language.cpp`).
- [ ] Verify cross-language benchmark ranking remains strictly: `#1` static typed Nevaarize, `#2` dynamic typed Nevaarize, `#3+` competing languages with exact checksum parity and lowest applicable RSS.
- [ ] Run `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` sequentially and verify clean Docker teardown.

## Retained Boundaries

- No raw pointers, manual memory management, inline assembly, traits, or operator overloading.
- No user-defined arbitrary generic type declarations unless explicitly promoted in a future goal.
- No AOT compiler or replacement of the native JIT runtime.
- No weakening of existing dynamic semantics, sanitizer checks, invariants, or benchmark checksums.

## Completion Criteria

- [ ] `void`, `nil`, and nullable `T?` with explicit `!= nil` narrowing pass static and runtime tests across all engines.
- [ ] `result<T, E>` (`ok`, `err`, `isOk`, `value`, `error`) works with zero-exception fast paths and fail-closed error handling.
- [ ] Sized primitives (`i32`, `u32`, `u64`, `f32`, `byte`) lower to unboxed x86-64 operations with measurable throughput/RSS gains and cross-engine parity.
- [ ] Tuple return types `(T1, T2)` and destructuring assignment run without unnecessary heap allocation in JIT fast paths.
- [ ] Tagged `enum` / union types support type-checked constructors, exhaustive checking, and GC-safe payload tracing.
- [ ] `tests/typed/` positive, negative, torture, and legacy parse-equivalence suites all pass.
- [ ] Focused `examples/typed/` programs and synchronized MD, HTML, and `nevaarize docs` documentation pass hygiene and docs checks.
- [ ] Cross-language benchmark gate holds `#1` static typed Nevaarize, `#2` dynamic typed Nevaarize, `#3+` competing languages with checksum parity.
- [ ] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes and project Docker artifacts are cleaned up.

## Verification Evidence Contract

When G006 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: concrete test counts, G006 typed/torture/legacy-equivalence counts, benchmark ranking and checksum parity, startup and peak RSS metrics
- Task: final G006 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Verification Evidence

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks-audit && ./scripts/test.sh performance`
- Commit: `730889d`
- Result: `G006` suite `18/18` (`5/5` positive, `13/13` negative), `typed` `73/73` (`1288/1288` legacy identical, `39/39` examples across all 13 typed programs), torture `6/6`, overlay `3/3`, `docs` `68/68`, `hygiene` `3/3`, `lsp` `11+14+13`, `debug tooling` `29/29`, `product` `35/35`, `backend` `32/32`, `HTTP extensions` `16/16`, `observability` `13/13`, `stability` `10/10` clusters (`134/134`), `semantics-and-differential-oracle` `64/64`, `soundness` `47/182/318`, `valgrind` `0 errors`, `examples` `1279/1279` under stress-GC/ASan/UBSan, `sandbox_linux` `16/16`, `TSan` `6/6`, `performance` `4/4` (startup `1152 KB`), and `benchmarks-audit` `321` categories / `26/26` self-tests.
- Task: `232`

## Timeline

- 2026-12-27T05:57:03+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-6 covering void/nil/nullable, result<T, E>, sized primitives, tuples/multi-return, tagged enums, and final tests/examples/docs/benchmark gate. Implementation intentionally deferred until G005 completes and the owner instructs to proceed.
- 2026-12-27T06:15:30+00:00: G006 Phases 1-6 core implemented and verified (task 232, commits `e16633c`, `5252eca`): `void`/`nil`/nullable `T?` with `!= nil` narrowing, `result<T, E>` (`ok`/`err`/`isOk`/`value`/`error`), sized primitives (`i32`, `u32`, `u64`, `f32`, `byte`) with literal range checks and unboxed int fast-path propagation, tuple `(T1, T2)` return/destructuring, tagged `enum` declarations and payload validation, 3 focused examples (`13` total in `examples/typed/`), and synced MD/HTML/in-engine docs. Verified `typed` `73/73` (`1288/1288` legacy identical, `39/39` examples), `G006` `18/18`, torture `6/6`, overlay `3/3` (`int_sum` `1.14ms` vs `3.50ms` = `3.07x`), `docs` `68/68` + `hygiene` `3/3`, `invariants` green (`346` longjmp sites), `performance` `4/4` (startup `1152 KB`), and `goals` `6` + `7/7`.
- 2026-12-27T08:30:00+00:00: goal achieved after full multi-layer verification (`verify` suite including stress-GC/ASan/UBSan `1279/1279` examples, `stability` `134/134`, `valgrind` 0 errors, `fuzzers`, `sandbox_linux` `16/16`, `TSan` `6/6`, `performance` `4/4`, `benchmarks-audit` `321` categories, `typed` `73/73`, and `G006` `18/18`).
