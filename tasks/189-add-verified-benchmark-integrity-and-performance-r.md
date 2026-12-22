---
id: "189"
title: "Add verified benchmark integrity and performance regression gates"
type: "test"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Test] Add verified benchmark integrity and performance regression gates

## Description
Add verified benchmark integrity and performance regression gates

## Acceptance Criteria
- [x] Verified benchmark suite covers arithmetic, string, array, struct, map, call recursion, and GC churn with final-state checks
- [x] Performance harness rejects missing checksums, below-floor throughput, and peak RSS above ceiling
- [x] Legacy strict-default and reassociation benchmark contracts remain green
- [x] Docker performance suite passes with recorded evidence

## Verification Evidence
- `languagebench/bench_verified.nva` adds eight checked workloads and emits `[PASS] verify` checksums plus metric rows.
- `tests/performance/run_benchmark_tests.py` validates legacy strict and reassociation runs plus the verified suite; default floors and `NEVAARIZE_PERF_MAX_RSS_KB` ceiling are enforced.
- `./scripts/test.sh performance` passed 3/3 in Docker: verified suite categories=8, checksums=8, peak RSS=21836 KB, elapsed=1.175s.

## Context / Notes
- Target files: languagebench/bench_verified.nva, tests/performance/run_benchmark_tests.py
- Dependencies: None
