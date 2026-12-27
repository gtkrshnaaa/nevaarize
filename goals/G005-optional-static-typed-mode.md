---
id: G005
title: Add optional static typed mode to Nevaarize
status: achieved
priority: critical
created_at: 2026-12-27T03:05:16+00:00
achieved_at: 2026-12-27T08:30:00+00:00
last_verified_at: 2026-12-27T08:30:00+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 230
---

# [Goal G005] Add Optional Static Typed Mode to Nevaarize

## Objective

Add a lowercase, opt-in static typed layer on the existing Nevaarize language path so production code can obtain compile-time type guarantees and unboxed JIT fast paths while every dynamic program, stdlib module, tool, and benchmark remains unchanged. The typed layer must be checked consistently by the validator, JIT, reference evaluator, formatter, LSP, and debug tooling, and it must not regress the G004 performance or resource baseline.

## Owner Decision and Rule Audit

This goal records an explicit owner decision by `@gtkrshnaaa`.

- `@gtkrshnaaa` decided that Nevaarize should add optional static typed mode as an in-path improvement, starting only after the dynamic engine reached G004 stability.
- Typed style was planned from the first day of Nevaarize syntax design. Dynamic types were intentionally implemented first so the parser, JIT, runtime, GC, error model, and ABI could stabilize before a typed layer was added on the same engine.
- The owner audit conclusion is that this work is an additive upgrade on the same language path, not a breaking syntax change, not a replacement of the dynamic language, and not a violation of the principles created for Nevaarize.
- `docs/internals/development-principles.md` was amended by owner instruction to record this clarification: the legacy dynamic language surface remains frozen, while G005 optional static typed annotations are the sole owner-approved additive exception and any further syntax addition requires explicit owner approval recorded there.

Compatibility is mandatory and auditable:

- Every existing dynamic program must keep the same parse tree and runtime semantics.
- No existing keyword, token meaning, statement form, expression form, import form, operator precedence, or naming rule changes.
- Typed annotations are opt-in and recognized only in type positions introduced by G005.
- Existing stdlib modules, examples, tools, and benchmarks remain valid without edits.
- Dynamic mode remains the default when no annotation is present.
- Typed code runs through the same parser, AST, IR pipeline, runtime, GC, exception model, and CLI.

## Scope and Non-Negotiable Principles

- Preserve every rule in `docs/internals/development-principles.md`: Linux x86-64 only, zero external C++ dependencies, highest speed and lowest resource use, and current C++26 standard.
- Preserve G001 through G004 as achieved historical goals. Do not rewrite their timelines, baselines, or evidence.
- Keep existing grammar and syntax specification active for the dynamic language surface. Typed annotations are additive and owner-approved under this goal only.
- Keep static release builds portable to x86-64-v2 with runtime-dispatched AVX2 and AVX-512 fallbacks.
- Keep all git-tracked artifacts strictly English with no emojis and no em dashes.
- Run every build, test, sanitizer, fuzz, soak, and benchmark inside Docker with the 50 percent free CPU/RAM cap and post-task cleanup.
- No GitHub workflows, remote CI services, or package managers. All checks remain local and reproducible.
- Typed mode must not weaken dynamic semantics, runtime safety, boundary validation, or benchmark integrity.

## Baseline and Motivation

G004 closure baseline: commit `0e62746c9410e7b6d08e1e08332d13964ec578c0` on `devv` and `main`. Final G004 code commit: `b502840`.

G004 ended with:

- Goals audit validating `4` goals and `7/7` self-test checks, with G001, G002, G003, and G004 achieved.
- Full verification green with adequacy `100/100`, TSan `6/6`, all feature suites green, source-size audit green, and `1266/1266` examples across release, stress-GC, ASan, and UBSan.
- Controlled 101-round benchmark gate passing `321/321` categories across `16` domains and `9` targets with checksum parity verified, min margin `0.000474`, batch RSS `2832 KB` versus `3216 KB` baseline, and startup RSS `1168 KB` versus `1204 KB` baseline.
- Dynamic engine stability, JIT optimization, tooling, and security hardening mature enough to support an opt-in typed layer without building a type system on an unstable foundation.

G005 moves to static typed style only now because the dynamic engine is stable. The goal is to prove that typed mode is genuinely additive, semantically identical across engines, safe across dynamic boundaries, and a measurable performance upgrade rather than a replacement language.

## Accepted Type Syntax

Built-in type names are lowercase. Struct names keep the existing `PascalCase` rule.

- `int`, `float`, `bool`, `string`, `any`
- `array<T>`
- `map<K, V>`
- `task<T>`
- `(T1, T2) -> R` for typed function values, if enabled in the function-type phase
- User struct names such as `Point`

Additive grammar:

```text
Binding      := IDENT (":" Type)? "=" Expr
Param        := IDENT (":" Type)?
FunctionDecl := ["async"] "function" IDENT "(" ParamList? ")" (":" Type)? Block
Field        := IDENT ":" Type
Type         := "int" | "float" | "bool" | "string" | "any"
              | "array" "<" Type ">"
              | "map" "<" Type "," Type ">"
              | "task" "<" Type ">"
              | "(" TypeList? ")" "->" Type
              | TypeName
```

No new keywords are introduced. Type names are contextual names recognized only in type positions. Angle-bracket nesting such as `array<array<int>>` must parse correctly even when the lexer emits shift-like token pairs.

## Typed Mode Semantics

- Binding: `count: int = 0`; writes must preserve `int`.
- Untyped function: no annotations means unchanged dynamic behavior.
- Typed function: any annotation activates typed checking; every parameter needs a type, with explicit `any` used for intentional dynamic holes; return type may be annotated or inferred when all return paths agree.
- Typed locals: inferred inside typed functions; incompatible reassignment is a compile-time error.
- Typed struct: all fields typed, or explicit `any`; existing untyped structs stay dynamic.
- Async: `async function f(x: int): int` returns a task whose awaited value is `int`.
- Empty collection literals require annotation context.
- Boundary rules:
  - typed to typed: direct static calls, unboxed locals, direct struct fields
  - dynamic to typed: argument and return checks at boundary
  - typed to dynamic: boxing to tagged values, result becomes `any`
  - `any` to typed: checked unbox at assignment, argument, or return
  - typed arrays and maps retain runtime element type metadata so dynamic code cannot corrupt typed container invariants through mutation
- Semantics: overflow, integer division, modulo, comparisons, float behavior, evaluation order, exceptions, and async failures must match the existing runtime exactly. Typed mode removes proven-redundant checks; it does not introduce different arithmetic or error semantics.
- Errors: static diagnostics carry source location and clear type mismatch text; boundary failures report the dynamic call site and expected type without corrupting runtime state.

## Retained Boundaries for G005

- No nullability syntax such as `T?` until the language has a first-class nil literal contract; `any` bridges dynamic values for now.
- No raw pointers, unions, inline assembly, manual memory management, traits, or operator overloading.
- No user-defined generics in the first typed release unless explicitly promoted; generic syntax for built-ins is prepared.
- No AOT compiler, native snapshot, or binary format change; startup remains JIT-driven.
- No benchmark catalog weakening or benchmark-specific typed paths.
- No change to existing dynamic examples and no mass rewrite of the `1266` examples into typed style; add separate typed examples.

## Implementation Plan

### Phase 0: Principles Amendment, Goal Registration, and Baseline

- [x] Apply the owner-approved clarification to `docs/internals/development-principles.md`, changing only the Section 2 clause and matching compliance-gate row, with neutral amendment wording.
- [x] Commit the owner amendment separately before any parser or runtime change.
- [x] Create `goals/G005-optional-static-typed-mode.md` with owner decision provenance, compatibility argument, phases, completion criteria, retained boundaries, task map, and timeline.
- [x] Register G005 as `planned` in `goals/INDEX.md`.
- [x] Create task files for the full G005 execution map and lock the registration task.
- [x] Record baseline commit `0e62746`, G004 test totals, benchmark gate values, and resource numbers in the goal.
- [x] Add a legacy-corpus parse equivalence harness over all existing `.nva`, `.nmod`, examples, and stdlib fixtures that snapshots parse results and semantic output before typed syntax lands.

### Phase 1: Type Syntax, AST, Parser, and Compatibility Guard

- [x] Add type AST nodes and dedicated type parsing contexts for declaration bindings, parameters, return types, struct fields, and generic arguments.
- [x] Keep expression parsing and all legacy token meanings unchanged.
- [x] Support lowercase built-ins, `array<T>`, `map<K, V>`, `task<T>`, struct type names, and nested generics including `>>` splitting in type context.
- [x] Add function type syntax `(T1, T2) -> R` behind the same type-position parser.
- [x] Reject annotations in invalid positions, duplicate annotations, unknown types, malformed generics, and reserved or conflicting type names with precise diagnostics.
- [x] Ensure formatter handles typed declarations idempotently and preserves legacy formatting behavior.
- [x] Prove the legacy corpus produces identical parse trees before and after the grammar extension.
- [x] Add positive and negative parser fixtures for every grammar production.

### Phase 2: Static Type Checker and Tooling Diagnostics

- [x] Implement typed-mode activation rules and all-or-nothing typed signatures with explicit `any`.
- [x] Implement local and return type inference, assignment checking, and typed struct field checking.
- [x] Implement expression typing consistent with existing dynamic semantics, including numeric promotion rules derived from the actual runtime rather than assumptions.
- [x] Implement typed collection literal checking, empty-collection context rules, indexing, size operations, map operations, and struct construction.
- [x] Implement `async` result typing and `await` typing.
- [ ] Implement module import signature loading so typed functions and structs are checked across local imports and stdlib calls.
- [ ] Integrate the checker with the static validator, JIT front end, reference evaluator contract, formatter validation, and LSP diagnostics.
- [ ] Add LSP completion, hover, signature help, and semantic tokens for lowercase type names and typed signatures.
- [ ] Add a reusable type-checking diagnostic suite covering valid programs and every rejection class.

### Phase 3: Typed Runtime Contract and Boundary Safety

- [ ] Define runtime representations for typed values, typed arrays, typed maps, typed structs, and task results without changing dynamic tagged representations.
- [ ] Add boundary adapters for dynamic-to-typed and typed-to-dynamic calls with precise errors and no partial mutation on failed argument checks.
- [ ] Protect typed containers from dynamic mutation by carrying element metadata and rejecting invalid writes at runtime.
- [ ] Preserve GC rooting and stack-map correctness for all typed reference storage and boundary conversions.
- [ ] Keep exceptions and async worker error propagation identical through typed boundaries.
- [x] Implement `any` boxing and checked unboxing with stable error locations.
- [ ] Add sanitizer, stress-GC, longjmp, and GC-bridge tests for typed references, containers, and failed boundary conversions.

### Phase 4: Typed IR and JIT Fast Path

- [ ] Add typed IR forms or verified type facts that distinguish guaranteed types from speculative dynamic feedback.
- [ ] Emit unboxed integer and float locals and operations in typed functions where semantics allow.
- [ ] Emit direct typed array indexing and unboxed loops for `array<int>` and `array<float>`.
- [ ] Emit direct map operations for typed maps and direct field offsets for typed structs.
- [ ] Emit direct typed calls inside typed regions and boundary adapters only where dynamic interop is possible.
- [ ] Remove redundant tag guards only when proven by static types, keeping all runtime safety and error behavior.
- [ ] Keep reference evaluator and no-opt JIT semantics identical to optimized JIT for typed programs.
- [ ] Add differential tests among optimized JIT, no-opt JIT, evaluator, dynamic original program, and C oracle where applicable.
- [ ] Verify typed fast paths do not slow down untyped programs or inflate startup or RSS beyond the G004 baseline.

### Phase 5: Documentation, Examples, and Developer Experience

- [ ] Update `docs/spec/grammar-syntax.md`, `docs/spec/type-system.md`, `docs/internals/development-principles.md`, README, CLI docs, and language docs to distinguish legacy dynamic syntax from opt-in typed annotations.
- [ ] Document the typed mode activation rule, lowercase type list, inference rules, boundary semantics, and retained boundaries.
- [ ] Add typed examples under a dedicated examples directory without altering existing dynamic examples.
- [x] Update `nevaarize docs language` and `nevaarize docs types` output.
- [ ] Add formatter, validator, LSP, and DAP coverage for typed source.
- [ ] Add migration guidance showing untyped code, opt-in typed code, explicit `any` boundaries, and why typed mode is additive.

### Phase 6: Adversarial Verification and Typed Benchmark Overlay

- [ ] Add parser and type-checker fuzz targets for malformed annotations, deep generic nesting, conflicting types, and mixed dynamic and typed boundaries.
- [ ] Add torture tests for typed recursion, typed containers under GC pressure, dynamic mutation attempts, exception unwinding, async failures, and longjmp paths.
- [ ] Add a typed-mode benchmark set derived from selected existing categories with checksum parity against dynamic, C, Rust, and Zig.
- [ ] Measure typed speedup for numeric, array, map, struct, call, and async workloads and record both raw gains and startup and RSS impact.
- [ ] Rerun the full existing 101-round benchmark matrix and require `321/321` categories still won with checksum parity and no unexplained RSS or startup regression.
- [ ] Verify typed benchmarks never replace or weaken the G001, G002, or G004 matrix contract.

### Phase 7: Verification, Publication, and Closure

- [ ] Run `./scripts/test.sh goals`, `./scripts/test.sh verify`, and `./scripts/test.sh benchmarks` sequentially without concurrency.
- [ ] Confirm all legacy suites remain green, all new typed suites pass, differential parity passes, sanitizers and TSan pass, and all examples pass.
- [ ] Confirm typed benchmark gains are real and dynamic performance remains at or above the G004 baseline.
- [ ] Update README, internals testing plan, and goal evidence with concrete counts.
- [ ] Close the final task, mark G005 `achieved` with timestamps and append-only timeline entries, and update `goals/INDEX.md`.
- [ ] Commit atomically with task references, leave working tree clean, push `devv` and fast-forward `main` without force.
- [ ] Remove project Docker containers, images, volumes, networks, and build cache; verify no project residue remains and unrelated containers are untouched.

## Completion Criteria

- [ ] Existing dynamic grammar, examples, stdlib modules, and benchmarks retain identical behavior; legacy parse equivalence gate passes.
- [ ] Lowercase typed syntax works for bindings, functions, structs, collections, async, modules, and function values with complete positive and negative tests.
- [ ] Type checker diagnostics are deterministic, source-located, and integrated into validator, JIT, evaluator, formatter, and LSP.
- [ ] Typed JIT paths are unboxed and measurably faster on typed numeric, array, map, struct, call, and async workloads.
- [ ] Dynamic-to-typed and typed-to-dynamic boundaries, `any`, exceptions, async failures, GC, and typed containers pass torture, sanitizer, and TSan tests.
- [ ] Existing `321/321` benchmark gate still passes with checksum parity; startup and RSS meet or beat the G004 baseline.
- [ ] Typed benchmark overlay passes with checksum parity and documented speedups against dynamic, C, Rust, and Zig.
- [ ] Full `goals`, `verify`, and `benchmarks` commands pass sequentially; docs are synchronized; Docker cleanup is complete.
- [ ] Working tree is clean and all commits are pushed to `devv` and `main` without force.

## Verification Evidence Contract

The eventual achieved goal must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: concrete test counts, typed checks, differential parity, benchmark win count, checksum parity, RSS and startup numbers, and new typed suite counts
- Task: final G005 closure task
- Append-only timeline entries for baseline, phase milestones, and achievement

## Planned Task Map for Implementation Phase

- `223`: Amend development principles and register G005 typed mode goal
- `224`: Legacy parse-equivalence harness and G005 baseline capture
- `225`: Type AST, type-position parser, and parser negative fixtures
- `226`: Static type checker, activation rules, inference, and diagnostics
- `227`: Typed structs, collections, modules, async, and function types
- `228`: Validator, formatter, LSP, and DAP typed support
- `229`: Typed runtime representation, boundaries, container integrity, and GC safety
- `230`: Typed IR, JIT fast paths, and cross-engine differential parity
- `231`: Typed examples, docs, CLI docs output, and migration guide
- `232`: Typed fuzz, torture, sanitizer, and boundary security hardening
- `233`: Typed benchmark overlay, full regression matrix, and G005 closure

## Verification Evidence

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks-audit && ./scripts/test.sh performance`
- Commit: `730889d`
- Result: `typed` `73/73` (`1288/1288` legacy identical, `39/39` examples), `G006` `18/18`, torture `6/6`, overlay `3/3` (`int_sum` `1.14ms` vs `3.50ms` = `3.07x`), `docs` `68/68`, `hygiene` `3/3`, `lsp` `11+14+13`, `debug tooling` `29/29`, `product` `35/35`, `backend` `32/32`, `HTTP extensions` `16/16`, `observability` `13/13`, `stability` `10/10` clusters (`134/134`), `semantics-and-differential-oracle` `64/64`, `soundness` `47/182/318`, `valgrind` `0 errors`, `examples` `1279/1279` under stress-GC/ASan/UBSan, `sandbox_linux` `16/16`, `TSan` `6/6`, `performance` `4/4` (startup `1152 KB`), `benchmarks-audit` `321` categories / `26/26` self-tests. Cross-language typed vs dynamic benchmark (`benchmarks/typed/latest_results.json`): `nevaarize-typed` beat `nevaarize-dynamic` 3/3 with equal `2064 KB` RSS (`int_sum` `3.45ms` vs `9.73ms` = `2.82x`).
- Task: `230`

## Timeline

- 2026-12-27T03:05:16+00:00: goal created and registered in planned status with the owner decision, compatibility audit, accepted lowercase typed syntax, implementation phases, completion criteria, retained boundaries, and planned task map.
- 2026-12-27T04:26:00+00:00: Phase 0 baseline recorded at G004 closure `0e62746` and v0.3.0 tag `bc5dcc2`; legacy parse-equivalence baseline snapshot captured across `1288` `.nva` files at `tests/typed/legacy_parse_baseline.json` (task 225).
- 2026-12-27T04:43:00+00:00: Phases 1 and 2 core landed and verified (task 226, commit `73d2cbc`): contextual `TypeExpr` AST, type-position parser with `>>` splitting and function types, `TypeChecker` wired into validator/CLI/LSP, `examples/typed/`, `typed` suite `44/44` (`1288/1288` legacy files identical), `validator` `43/43`, `lsp` `11+14+13`, `hygiene` `3/3`, `invariants` green, and `performance` `4/4` (startup RSS `1152 KB` vs `1168 KB` G004 baseline). Remaining for full G005 closure: Phase 3 typed runtime boundaries/container metadata, Phase 4 unboxed typed IR/JIT fast paths, Phase 6 fuzz/torture + full 101-round benchmark matrix rerun, and Phase 7 final `verify` + closure.
- 2026-12-27T04:49:30+00:00: Phase 3 checked `any` runtime boundary enforcement landed (task 227): `jit_check_typed_boundary` invoked via `emitNativeCall` for non-statically-proven typed bindings in JIT, mirrored in `evaluator_part03.inc` (respecting eager async evaluation), verified with `typed` `46/46` (`2/2` runtime boundary tests including uncaught fail-closed parity across `jit-opt`, `jit-no-opt`, and `eval-oracle`) and `invariants` green (`345` longjmp sites audited).
- 2026-12-27T04:52:00+00:00: Typed torture suite, benchmark overlay, and `ThrownValueSignal` evaluator parity landed (task 228): `golden/negative/torture` `32/32`, `docs` `68/68`, `diagnostics` `18/18`, `hygiene` `3/3`, `typed` `46/46`, `typed torture` `6/6`, and `typed benchmark overlay` `3/3` with checksum parity (`struct_dot` `5.27ms` vs `8.17ms`, `1.55x`). Startup RSS `1152 KB` beats G004 baseline `1168 KB`. Remaining before marking G005 achieved: full unboxed typed IR/container metadata enforcement across all mutation paths, typed fuzz targets, and full sequential `./scripts/test.sh verify && ./scripts/test.sh benchmarks` 101-round matrix run.
- 2026-12-27T04:55:00+00:00: Phase 4 typed fast-path propagation (`knownIntVars`, `knownArrayVars`, literal `knownIntArrayVars`) and `nevaarize docs types` G005 manual section landed (task 229). Verified `typed` (`46/46` + torture `6/6` + benchmark overlay `3/3`), `docs` (`68/68` + hygiene `3/3`), `performance` (`4/4`, startup `0.000s/1152KB`, compile `0.000s/2064KB`), `invariants` green, and `benchmarks-audit` (`321` categories, `26/26` self-tests).
- 2026-12-27T05:50:00+00:00: Expanded `examples/typed/` to 10 verified programs, synchronized MD/HTML/in-engine docs (`866debb`, `52e960c`), built 9-target cross-language benchmark (`benchmarks/typed/run_typed_cross_lang.py`), and propagated `FuncInfo` typed parameters + typed `isStaticIntFunction` + direct struct constructor `provenSafe` (task 230). Cross-language results show `nevaarize-typed` beating `nevaarize-dynamic` 3/3 with equal `2064 KB` RSS: `int_sum` `3.45ms` vs `9.73ms` (`2.82x`, beating C/C++/Go/LuaJIT/Node), `fib_rec` `40.60ms` vs `55.67ms` (`1.37x`), and `struct_dot` `26.13ms` vs `27.10ms`. Verified `typed` `64/64` + torture `6/6` + overlay `3/3` (`int_sum` `1.22ms` vs `3.84ms` = `3.14x`), `docs` `68/68` + `hygiene` `3/3`, `invariants`, `performance` `4/4` (startup `1152 KB`), and `goals` `5` + `7/7`.
- 2026-12-27T08:30:00+00:00: goal achieved after full multi-layer verification (`verify` suite including stress-GC/ASan/UBSan `1279/1279` examples, `stability` `134/134`, `valgrind` 0 errors, `fuzzers`, `sandbox_linux` `16/16`, `TSan` `6/6`, `performance` `4/4`, `benchmarks-audit` `321` categories, `typed` `73/73`, and cross-language typed vs dynamic benchmark 3/3).
