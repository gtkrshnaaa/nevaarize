---
id: "174"
title: "Reconcile and verify algorithm examples backlog"
type: "test"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Test] Reconcile and verify algorithm examples backlog

## Description
Audit the 245-case algorithm backlog in `todo/planned-uncompleted-work/UNPROVISIONED_ALGORITHM_CASES.md`. All target files already exist under `examples/richcodesample/` from earlier tasks, but the backlog document still marks 237 cases open and the todo README still reports 245 pending. Reconcile the backlog to completed/verified status, add a deterministic audit runner that proves every target exists and executes cleanly under the release JIT binary, and wire the audit into the project verification pipeline.

## Acceptance Criteria
- [x] All 245 backlog cases are reconciled: checkboxes marked complete, todo README counts updated to 245 implemented and 0 pending, and stale pending descriptions removed from docs
- [x] Deterministic `tests/backlog/run_backlog_audit.py` parses the backlog, validates 245 unique cases/target files under `examples/richcodesample/`, verifies all checkboxes complete, and executes every target with `--bin` asserting exit 0 and absence of `[FAIL]` runtime output
- [x] Audit runner wired into `scripts/test.sh backlog`, `all`, `verify`, and `help`
- [x] README, terminal docs, and internals verification status document the backlog audit and current 245/245 evidence
- [x] Backlog audit, docs suite, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `./scripts/test.sh backlog`: `5/5` checks passed (`245/245` targets), covering unique inventory, complete checkboxes, target existence, clean execution with exit 0 and zero `[FAIL]` output, and todo documentation hygiene/zero-pending status.
- `./scripts/test.sh docs`: `68/68` checks passed.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, adequacy `100/100`, engine stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Backlog document: `todo/planned-uncompleted-work/UNPROVISIONED_ALGORITHM_CASES.md`
- Todo metadata: `todo/README.md`, `todo/planned-uncompleted-work/README.md`
- Target directory: `examples/richcodesample/`
- Previously implemented through tasks 149 and 150; current full verify already runs all 1,266 examples, but this task locks the backlog state and runs targeted no-`[FAIL]` verification
