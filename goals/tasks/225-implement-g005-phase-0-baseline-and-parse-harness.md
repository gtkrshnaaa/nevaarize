---
id: "225"
title: "G005 Phase 0 baseline capture and legacy parse-equivalence harness"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G005 Phase 0 baseline capture and legacy parse-equivalence harness

## Description
Capture the G004/v0.3.0 baseline metadata inside G005 and add a deterministic legacy corpus validation and parse-equivalence harness covering all existing `.nva` examples, stdlib fixtures, and tests before any typed syntax changes land.

## Acceptance Criteria
- [x] Lock `tasks/CURRENT.md` to task 225
- [x] Record G004 closure commit `0e62746`, v0.3.0 tag `bc5dcc2`, test totals, benchmark gate values, and resource numbers in `goals/G005-optional-static-typed-mode.md`
- [x] Create `tests/typed/run_legacy_parse_equivalence.py` to snapshot and verify legacy corpus `-grammar` diagnostics and exit codes
- [x] Generate baseline snapshot using the pre-G005 `bin/nevaarize` binary
- [x] Pass `tests/goals/audit_goals.py` and `tests/goals/test_audit_goals.py`
- [x] Commit atomically on `devv`

## Verification Evidence
- `python3 tests/typed/run_legacy_parse_equivalence.py --write`: `1288` files snapshotted to `tests/typed/legacy_parse_baseline.json`.
- `python3 tests/goals/audit_goals.py && python3 tests/goals/test_audit_goals.py`: `5 goals validated`, self-test `7/7`.

## Context / Notes
- Task numbering adjusted from the G005 draft map because task 224 was used for the v0.3.0 release.
