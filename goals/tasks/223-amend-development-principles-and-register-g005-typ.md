---
id: "223"
title: "Amend development principles and register G005 typed mode goal"
type: "docs"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Docs] Amend development principles and register G005 typed mode goal

## Description
Record the owner-approved clarification for optional static typed annotations in the development principles and register G005 with its full objective, syntax contract, phases, completion criteria, boundaries, and task map.

## Acceptance Criteria
- [x] Amend `docs/internals/development-principles.md` Section 2 and the compliance row with neutral owner-approved G005 typed annotation clarification
- [x] Commit the principles amendment separately before goal registration
- [x] Create `goals/G005-optional-static-typed-mode.md` with objective, owner decision and audit, accepted lowercase typed syntax, phases, completion criteria, retained boundaries, verification contract, task map, and timeline
- [x] Register G005 as planned in `goals/INDEX.md` with matching metadata and verify command
- [x] Update `goals/README.md` with G004 achieved and G005 planned references
- [x] Pass goals audit 5 goals validated and 7/7 self-test checks inside Docker
- [x] Push changes to `devv` and `main`
- [x] Clean up project Docker image and build cache

## Verification Evidence
- `./scripts/test.sh goals`: `5 goals validated, timeline and INDEX checks passed`, self-test `7/7`.
- Direct audit: `python3 tests/goals/audit_goals.py` and `python3 tests/goals/test_audit_goals.py` passed.
- Principles amendment commit: `48c9195`.
- Goal file: `goals/G005-optional-static-typed-mode.md`.

## Context / Notes
- Target files: `docs/internals/development-principles.md`, `goals/G005-optional-static-typed-mode.md`, `goals/INDEX.md`, `goals/README.md`.
- Dependencies: G004 closure at `0e62746`.
- G005 implementation begins with task 224 after registration.
