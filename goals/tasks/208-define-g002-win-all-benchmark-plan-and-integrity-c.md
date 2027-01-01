---
id: "208"
title: "Define G002 win-all benchmark plan and integrity contract"
type: "feature"
status: "done"
created_at: "2026-12-23"
updated_at: "2026-12-23"
---

# [Feature] Define G002 win-all benchmark plan and integrity contract

## Description
Define the second persistent goal G002 with a production-grade implementation plan and checksum integrity contract for winning every G001 benchmark category.

## Acceptance Criteria
- [x] Create `goals/G002-win-all-g001-benchmark-categories.md` in English with frontmatter, objective, scope, baseline, integrity contract, phased implementation plan, completion criteria, verification evidence placeholder, and initial timeline entry
- [x] Register G002 in `goals/INDEX.md` with exact metadata parity
- [x] Update `goals/README.md` file layout to list the achieved G001 goal and active G002 goal
- [x] Keep all tracked goal content strictly English with no emojis and no em dashes
- [x] Pass `./scripts/test.sh goals` with 2 goals validated
- [x] Pass `./scripts/test.sh hygiene` with 3/3 checks

## Implementation Summary
- Added active goal G002 targeting rank first in all 321 G001 benchmark categories with zero losses, preserving G001 as historical baseline.
- Documented G001 baseline score of 1 win and 320 losses, including head-to-head per-target wins and the single overall win at `backend.json_ops.p02`.
- Defined the integrity contract covering genuine workload execution, language-neutral checksum strengthening, timing cross-checks, mutation tests, randomized out-of-catalog conformance runs, and bans on benchmark identity detection, hardcoded checksums, closed-form replacements, and test weakening.
- Defined eight implementation phases: gap analysis, integrity and measurement hardening, compiler and JIT foundations, memory and collections, strings and IO and JSON, numeric and array and algorithm loops, concurrency, startup and footprint, and final full-matrix validation.
- Defined completion criteria requiring rank first in all 321 categories, checksum parity, repeated full-matrix validation, full verify, clean tree, and pushes to `devv` and `main`.
- Updated goals index and README layout while keeping all content in English.

## Verification Evidence
- `./scripts/test.sh goals` passed with `GOALS208_RC=0` and `[PASS] goals audit: 2 goals validated, timeline and INDEX checks passed`.
- `./scripts/test.sh hygiene` passed with `HYGIENE_RC=0` and `[PASS] language hygiene suite: 3/3 checks passed`.
- Goal document commit: `ae7415c`.

## Context / Notes
- Target files: `goals/G002-win-all-g001-benchmark-categories.md`, `goals/INDEX.md`, `goals/README.md`.
- G001 remains achieved at historical baseline commit `3238799`.
- G002 status remains active; implementation will proceed in follow-up tasks.
