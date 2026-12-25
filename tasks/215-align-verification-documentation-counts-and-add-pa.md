---
id: "215"
title: "Align verification documentation counts and add parity guard"
type: "docs"
status: "done"
created_at: "2026-12-25"
updated_at: "2026-12-25"
---

# [Docs] Align verification documentation counts and add parity guard

## Description
Correct stale verification counts across documentation and embedded terminal docs, then add an automated validator fixture parity check.

## Acceptance Criteria
- [x] Correct validator fixture count from 42 to 43 in README and embedded docs
- [x] Update product API count from 33 to 35 and sandbox count from 8 to 9 across docs
- [x] Document the diagnostics suite and its 18 checks
- [x] Add automated documentation parity guard deriving validator fixture count from fixtures
- [x] Pass docs suite 68/68 and language hygiene 3/3

## Verification Evidence
- `./scripts/test.sh docs` passed `68/68` docs checks and `3/3` language hygiene checks.
- Commit: `e03e7f9`.

## Context / Notes
- Target files: `README.md`, `docs/SECURITY.md`, `docs/PRODUCT_HARNESS.md`, `docs/internals/testing-and-hardening-plan.md`, `docs/internals/backend-guide.md`, `core/src/docs_platform.cpp`, `core/src/docs_modules.cpp`, `tests/docs/run_docs_tests.py`.
- Dependencies: tasks 212 to 214.
