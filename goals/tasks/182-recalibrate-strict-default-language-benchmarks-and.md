---
id: "182"
title: "Recalibrate strict-default language benchmarks and add performance contract gate"
type: "performance"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Performance] Recalibrate strict-default language benchmarks and add performance contract gate

## Description
Complete the remaining default-mode benchmark recalibration roadmap item by running the multi-language `languagebench` comparison under strict sequential IEEE-754 defaults, publishing strict-default and opt-in reassociation reports, and adding a deterministic performance contract gate verifying both benchmark modes execute cleanly and emit finite metrics for every category.

## Acceptance Criteria
- [x] `languagebench/runComparison.sh` reports the active Nevaarize float mode explicitly, supports `BENCH_REPORT_FILE` output selection, preserves strict defaults when `NEVAARIZE_FLOAT_REASSOC` is unset or `0`, and supports opt-in reassociation when set
- [x] Strict-default `languagebench/battle_report_strict.txt` and opt-in `languagebench/battle_report.txt` are generated from the current sandboxed release binary with same-run methodology, and the report headers identify each mode
- [x] `tests/performance/run_benchmark_tests.py` executes `languagebench/bench_nevaarize.nva` in strict-default and opt-in modes, parses all five benchmark categories, validates finite positive timings and operations per second, and checks the expected report shape
- [x] `scripts/test.sh performance`, `all`, and `verify` include the benchmark contract gate; README, docs/harness/BENCHMARKS.md, docs/internals/testing-and-hardening-plan.md, docs/index.html, and embedded terminal docs publish strict-default numbers, report links, and updated verification counts
- [x] Performance benchmark numbers in README and docs/index.html match the new strict-default report, while opt-in reassociation results remain available in `battle_report.txt`
- [x] Targeted suites, language hygiene, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `languagebench/runComparison.sh` now records the active Nevaarize float mode in every report header, supports `BENCH_REPORT_FILE` output selection, and leaves strict sequential IEEE-754 defaults intact when `NEVAARIZE_FLOAT_REASSOC` is unset or `0`.
- Sandboxed same-run reports were generated: `languagebench/battle_report_strict.txt` (strict sequential default: 25,130M Integer Add, 1,676M Double Arith, 2,374M String Concat, 689M Array Push, 103,168M Struct Access, 7.27 MB peak RSS) and `languagebench/battle_report.txt` (opt-in reassociation: 11,916M Double Arith).
- `tests/performance/run_benchmark_tests.py` passes `2/2` checks validating strict-default and opt-in benchmark runs, all five categories, finite positive timings, operations per second, and clean output shape; wired into `./scripts/test.sh performance`, `all`, and full verification.
- Targeted checks: `./scripts/test.sh performance` passed `2/2`; `./scripts/test.sh docs` passed docs `68/68` and language hygiene `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- All benchmark runs execute inside the resource-capped Docker sandbox with CPU 0 pinned and warmed per process.
- No runtime semantics change: strict sequential IEEE-754 remains the default and `NEVAARIZE_FLOAT_REASSOC=1` remains opt-in.
- Only standard C++26/POSIX runtime and existing repository tooling are used; no external dependencies are added to the language.
