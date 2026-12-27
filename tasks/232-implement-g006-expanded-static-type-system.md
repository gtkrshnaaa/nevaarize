---
id: "232"
title: "Implement G006 expanded static type system"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] Implement G006 expanded static type system

## Description
Implement all 6 phases of Goal G006: `void`/`nil` and nullable `T?` with explicit `!= nil` narrowing, `result<T, E>` (`ok`, `err`, `isOk`, `value`, `error`), sized numeric primitives (`i32`, `u32`, `u64`, `f32`, `byte`), tuple/multi-return `(T1, T2)` with destructuring assignment, tagged `enum` declarations with constructors and payload validation, plus tests, focused examples, synchronized MD/HTML/in-engine docs, and verification.

## Acceptance Criteria
- [x] Phase 1: `void`, `nil` literal/type, nullable `T?` syntax, and `!= nil` narrowing
- [x] Phase 2: `result<T, E>` with `ok`, `err`, `isOk`, `value`, `error` lowered cleanly after static checking
- [x] Phase 3: Sized numeric primitives `i32`, `u32`, `u64`, `f32`, `byte` in AST/parser/checker/JIT with literal range checks
- [x] Phase 4: Tuple return/binding types `(T1, T2)` and destructuring assignment `q, r = expr`
- [x] Phase 5: Tagged `enum` declarations, constructors, and payload validation
- [x] Phase 6: G006 tests (`tests/typed/run_g006_tests.py`), 3 focused examples under `examples/typed/`, updated MD/HTML/`nevaarize docs`, build & verify in Docker, legacy equivalence 1288/1288 green, and Docker cleanup

## Verification Evidence
- `./scripts/test.sh build`: clean release build; linkage allowlist verified.
- `./scripts/test.sh typed`: `73/73` G005 (`1288/1288` legacy identical, `39/39` typed examples), `18/18` G006, `6/6` torture, `3/3` benchmark overlay (`int_sum` `1.14ms` typed vs `3.50ms` dynamic = `3.07x`).
- `./scripts/test.sh docs`: `68/68` + `3/3` hygiene.
- `./scripts/test.sh invariants`: GC `46/46`, GC verify `46/46`, codegen `13/13`, `89` bridges, `346` longjmp sites, `105` handles, soundness `47/182/318`.
- `./scripts/test.sh performance`: `4/4` (startup `1152 KB`, compile `2064 KB`).
- `./scripts/test.sh goals`: `6 goals validated`, `7/7` self-tests.
