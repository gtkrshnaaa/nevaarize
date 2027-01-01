---
id: "231"
title: "Register G006 expand static type system goal"
type: "docs"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Docs] Register G006 expand static type system goal

## Description
Create and register formal goal `G006` (`goals/G006-expand-static-type-system.md`) covering `void`/`nil` and nullable `T?`, `result<T, E>`, sized/unboxed numeric primitives (`i32`, `u32`, `u64`, `f32`, `byte`), tuple/multi-return `(T1, T2)`, tagged `enum`/union types, and final tests, examples, docs, and benchmark ranking gates.

## Acceptance Criteria
- [x] Create `goals/G006-expand-static-type-system.md` matching repository metadata and timeline schema
- [x] Register `G006` as `planned` in `goals/INDEX.md`
- [x] List `G006` in `goals/README.md`
- [x] Pass `goals` audit (`6 goals validated`, `7/7` self-tests) and `hygiene` (`3/3`)
- [x] Do not begin implementing G006 code yet

## Verification Evidence
- `python3 tests/goals/audit_goals.py && python3 tests/goals/test_audit_goals.py`: `6 goals validated, timeline and INDEX checks passed`, self-test `7/7`.
- `python3 tests/docs/run_language_hygiene.py`: `3/3` checks passed.
