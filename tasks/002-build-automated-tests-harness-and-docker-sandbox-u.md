---
id: "002"
title: "Build automated tests harness and Docker sandbox upgrades"
type: "test"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Test] Build automated tests harness and Docker sandbox upgrades

## Description
Upgrade the isolated Docker test sandbox with live 50%-of-free resource enforcement, clang libFuzzer, and python3 tooling, and implement the multi-layer automated test suite under `tests/` (golden, negative, torture, stress-gc, differential fuzzer/oracle, and libFuzzer targets) without removing any scripts in `examples/`.

## Acceptance Criteria
- [x] `Dockerfile`, `docker-compose.yml`, `Makefile`, and `scripts/test.sh` enforce dynamic 50%-of-free CPU/RAM limits and support release, debug, asan, stress-gc, valgrind, differential, and fuzz targets
- [x] Golden and negative test runners and test cases exist in `tests/golden/` and `tests/negative/`
- [x] Combinatorial micro-semantics torture suite exists in `tests/torture/`
- [x] Differential random program generator, reference oracle, and shrinker exist in `tests/differential/`
- [x] Frontend and JIT libFuzzer harnesses exist in `tests/fuzz/`
- [x] Baseline test run executed inside Docker sandbox to record failing (RED) defects

## Context / Notes
- Target files: `Dockerfile`, `docker-compose.yml`, `Makefile`, `scripts/test.sh`, `tests/**`
- Dependencies: None
