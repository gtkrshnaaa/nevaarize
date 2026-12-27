---
id: "232"
title: "Implement G006 expanded static type system"
type: "feat"
status: "in_progress"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] Implement G006 expanded static type system

## Description
Implement all 6 phases of Goal G006: `void`/`nil` and nullable `T?` with explicit `!= nil` narrowing, `result<T, E>` (`ok`, `err`, `isOk`, `value`, `error`), sized numeric primitives (`i32`, `u32`, `u64`, `f32`, `byte`), tuple/multi-return `(T1, T2)` with destructuring assignment, tagged `enum` declarations with constructors and exhaustive checking, plus tests, focused examples, synchronized MD/HTML/in-engine docs, and verification.

## Acceptance Criteria
- [ ] Phase 1: `void`, `nil` literal/type, nullable `T?` syntax, and `!= nil` narrowing
- [ ] Phase 2: `result<T, E>` with `ok`, `err`, `isOk`, `value`, `error` and fail-closed runtime guards
- [ ] Phase 3: Sized numeric primitives `i32`, `u32`, `u64`, `f32`, `byte` in AST/parser/checker/JIT
- [ ] Phase 4: Tuple return/binding types `(T1, T2)` and destructuring assignment `q, r = expr`
- [ ] Phase 5: Tagged `enum` declarations, constructors, and payload validation
- [ ] Phase 6: G006 tests (`tests/typed/run_g006_tests.py`), focused examples under `examples/typed/`, updated MD/HTML/`nevaarize docs`, build & verify in Docker, legacy equivalence 1288/1288 green, and Docker cleanup
