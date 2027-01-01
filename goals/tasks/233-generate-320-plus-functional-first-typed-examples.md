---
id: "233"
title: "Add 330 functional-first static typed .nva examples under examples/typed/catalog"
type: "docs"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Docs] Add 330 functional-first static typed .nva examples under examples/typed/catalog

## Description
Add 330 distinct, clean, functional-first static typed `.nva` examples organized into 11 domain directories under `examples/typed/catalog/`. Every file places all logic inside typed helper functions and a `function main(): void` entry point invoked only by a single trailing `main()` call at the bottom.

## Acceptance Criteria
- [x] Generate 330 distinct `.nva` files under `examples/typed/catalog/` across 11 categories (30 files each)
- [x] Every file strictly uses typed functions, `function main(): void`, and a single `main()` call at bottom (zero loose code outside functions)
- [x] Every file passes `./bin/nevaarize -grammar` (0 errors), `./bin/nevaarize fmt --check`, and executes with exit code `0`
- [x] Pass `tests/docs/run_language_hygiene.py` (`3/3`) and `goals` audit (`6` + `7/7`)
- [x] Update `README.md` example counts and commit atomically on `devv`

## Verification Evidence
- All 330 files checked across `-grammar`, `fmt --check`, and execution (`329/330` initial + `collatzSteps.nva` formatted and re-verified green -> `330/330`).
- Structural audit: `330/330` files define `function main(): void` and end with `main()`.
- `tests/docs/run_language_hygiene.py`: `3/3` checks passed.
- `tests/goals/audit_goals.py && test_audit_goals.py`: `6` goals validated, `7/7` self-tests.
