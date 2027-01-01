---
id: "206"
title: "Scaffold persistent goals registry and initial benchmark matrix goal"
type: "feature"
status: "done"
created_at: "2026-12-23"
updated_at: "2026-12-23"
---

# [Feature] Scaffold persistent goals registry and initial benchmark matrix goal

## Description
Scaffold persistent goals registry and initial benchmark matrix goal

## Acceptance Criteria
- [x] Create goals registry documentation with lifecycle, schema, timeline, and evidence rules
- [x] Create INDEX.md and the initial active G001 benchmark matrix goal
- [x] Add mechanical goals audit with append-only timeline and INDEX parity checks
- [x] Add fixture self-tests for valid, missing evidence, missing repair task, INDEX mismatch, chronological order, and append-only checks
- [x] Wire goals audit into `./scripts/test.sh goals`, `all`, and `verify`
- [x] Document goals registry in README, benchmark docs, and hardening plan
- [x] Pass full `./scripts/test.sh verify`

## Implementation Summary
- Added `goals/README.md` defining allowed statuses, frontmatter schema, append-only timeline rules, evidence requirements, repair workflow, and audit command.
- Added `goals/INDEX.md` and active goal `goals/G001-exhaustive-cross-language-benchmark-matrix.md` for the 300+ category benchmark matrix against Nevaarize, C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT on, and Node.js.
- Added `tests/goals/audit_goals.py` validating frontmatter, status, priority, ISO timestamps with timezone, timeline chronology, achieved evidence markers, repair task references, INDEX parity, file naming, and append-only timeline preservation against git HEAD when available.
- Added `tests/goals/test_audit_goals.py` and fixtures covering repository validity, valid achieved goal, missing evidence, regression without repair task, INDEX mismatch, reversed timeline, and append-only mutation with git or monkeypatched fallback when the Docker image lacks git.
- Added `./scripts/test.sh goals` and wired audit plus self-test into `all` and `verify`.
- Linked the goals registry from `README.md`, `docs/internals/testing-and-hardening-plan.md`, and `docs/harness/BENCHMARKS.md`.

## Verification Evidence
- `./scripts/test.sh goals` passed: `[PASS] goals audit: 1 goals validated, timeline and INDEX checks passed` and `[PASS] goals self-test: 7/7 fixture and repository checks passed`.
- `./scripts/test.sh verify` passed with `VERIFY_RC=0` and `[OK] Full verification pipeline passed.`
- Full pipeline results included docs `68/68`, language hygiene `3/3`, goals audit and self-test pass, performance `4/4`, adequacy `100/100`, stability `134/134`, backend `32/32`, TSan `6/6`, and examples `1266/1266`.

## Commits
- `b7f44cf` feat(goals): add persistent goals registry and G001 benchmark matrix goal
- `1d95d7b` test(goals): add goals audit with fixture self-tests
- `cd7f5de` test(goals): wire goals audit into sandbox test modes
- `eb9e933` docs(goals): document persistent goals registry and G001 linkage
- `2b02b0d` test(goals): make append-only self-test portable without git binary

## Context / Notes
- Target files: `goals/*`, `tests/goals/*`, `scripts/test.sh`, `README.md`, `docs/internals/testing-and-hardening-plan.md`, `docs/harness/BENCHMARKS.md`.
- Dependencies: None.
