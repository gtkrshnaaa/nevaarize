---
id: "207"
title: "Implement G001 300+ category cross-language benchmark matrix"
type: "feature"
status: "done"
created_at: "2026-12-23"
updated_at: "2026-12-23"
---

# [Feature] Implement G001 300+ category cross-language benchmark matrix

## Description
Implement G001 300+ category cross-language benchmark matrix

## Acceptance Criteria
- [x] Generate a 321-category catalog across all 16 G001 domains with explicit applicability and reasons
- [x] Add catalog audit for schema, unique ids, domain coverage, target partition, and generated parity
- [x] Implement checksummed benchmark targets for Nevaarize, C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT, and Node.js
- [x] Add rotating-round matrix runner with warmup, median aggregation, external runtime probes, and checksum parity failure
- [x] Add catalog/runner self-tests and wire `benchmarks-audit` and `benchmarks` into `./scripts/test.sh`
- [x] Publish `benchmarks/results/latest/summary.md`, `summary.csv`, and `results.json`
- [x] Pass full `./scripts/test.sh verify`
- [x] Record baseline matrix evidence in G001 and mark G001 achieved
- [x] Push verified changes to `devv` and `main`

## Implementation Summary
- Added deterministic catalog generator and generated 321 categories across 16 domains.
- Added `benchmarks/catalog/audit_catalog.py` enforcing schema version, modulus, exact target list, 16-domain coverage, at least 300 unique categories, id prefixes, applicability partition, non-empty exclusion reasons, runtime probe shape, and generator parity.
- Added nine target implementations under `benchmarks/targets/` using a shared stdin/stdout protocol with warmup checksum checks and final-state invariants.
- Added `benchmarks/runners/run_matrix.py` that builds targets inside the sandbox, runs rotating rounds, measures external process startup probes, validates checksum parity across rounds and languages, and writes results.json, summary.csv, and summary.md.
- Added `tests/benchmarks/run_benchmark_matrix_tests.py` with 12 catalog, applicability, and parser checks.
- Wired `goals`, `benchmarks-audit`, and `benchmarks` test modes and documentation links.
- Published verified 3-round baseline results and achieved G001.

## Verification Evidence
- `./scripts/test.sh benchmarks` passed: `[PASS] benchmark catalog audit: 321 categories across 16 domains, 3 external runtime probes, 9 targets`; `[PASS] benchmark self-test: 12/12 catalog, applicability, and parser checks passed`; `[PASS] benchmark matrix: 321 categories, 9 targets, 3 rounds, 2849 measured pairs, 40 not_applicable pairs, checksum parity verified`.
- `./scripts/test.sh verify` passed with `VERIFY207_RC=0` and `[OK] Full verification pipeline passed.` including goals `1` validated and self-test `7/7`, benchmark catalog audit and self-test, docs `68/68`, language hygiene `3/3`, adequacy `100/100`, stability `134/134`, backend `32/32`, TSan `6/6`, and examples `1266/1266`.
- `./scripts/test.sh goals` passed after G001 moved to achieved with timeline and INDEX parity.
- Matrix baseline commit: `a9ac495`.

## Context / Notes
- Target files: `benchmarks/*`, `tests/benchmarks/*`, `scripts/test.sh`, `goals/*`, docs links.
- Dependencies: none added; all nine toolchains already present in the sandbox image.
