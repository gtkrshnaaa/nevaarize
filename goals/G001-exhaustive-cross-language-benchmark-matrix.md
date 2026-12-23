---
id: G001
title: Exhaustive cross-language benchmark matrix (300+ categories)
status: achieved
priority: critical
created_at: 2026-12-23T08:34:25+07:00
achieved_at: 2026-12-23T09:50:21+07:00
last_verified_at: 2026-12-23T09:56:19+07:00
verify: "./scripts/test.sh goals && ./scripts/test.sh benchmarks"
task: null
---

# [Goal G001] Exhaustive Cross-Language Benchmark Matrix

## Objective

Build and publish a verified benchmark matrix with at least 300 categories across the 16 computing domains already cataloged. The matrix compares Nevaarize against exactly nine target implementations:

- Nevaarize
- C
- C++
- Rust
- Zig
- Go
- LuaJIT
- PHP 8 with JIT enabled
- Node.js

Python, Java, PHP without JIT, Lua 5.4 without JIT, and other slower or non-target runtimes are excluded from the primary matrix.

## Scope

- Catalog at least 300 unique benchmark categories from numeric, arrays, tensors, SIMD, strings, Unicode, parsing, collections, memory, GC, cache, functions, object model, control flow, errors, compiler, JIT, startup, footprint, tooling, concurrency, async, scheduler, files, storage, serialization, databases, data processing, networking, protocols, distributed systems, systems, OS, process, security, crypto, backend, API, observability, graphics, media, geometry, games, ML, AI, data science, statistics, algorithms, graphs, optimization, simulation, reliability, adversarial, resource, energy, and portability domains.
- Every category records a stable id, domain, title, unit, kind, applicable targets, checksum or final-state verification rule, workload parameters, and applicability notes.
- Every applicable target has a real implementation and measured result. Any `not_applicable` entry must have an explicit documented reason.
- Every implementation checks or emits a final checksum and fails on mismatch. Silent skips and unchecked results are forbidden.
- Benchmark execution stays inside the resource-capped Docker sandbox with deterministic seeds, warmup, repeated rounds, rotating order, and median results.

## Completion Criteria

- [x] `goals/` scaffolding, audit script, fixtures, and `./scripts/test.sh goals` exist and pass.
- [x] Catalog contains at least 300 unique categories across the 16 domains.
- [x] Catalog audit validates schema, unique ids, domain coverage, and applicability declarations.
- [x] All nine target implementations build inside the sandbox.
- [x] All applicable category and target pairs report verified measurements with checksum parity.
- [x] All `not_applicable` declarations include a reason.
- [x] Runner produces `benchmarks/results/latest/summary.md`, `summary.csv`, and `results.json`.
- [x] Baseline matrix evidence is recorded in this goal timeline and verification section.
- [x] Full `./scripts/test.sh verify` passes.
- [x] Working tree is clean and changes are pushed to `devv` and `main`.

## Verification Evidence

Command: `./scripts/test.sh goals && ./scripts/test.sh benchmarks-audit && ./scripts/test.sh benchmarks`
Commit: a9ac495
Result: 321 categories across 16 domains, 9 targets, 3 rotating rounds, 2849 measured applicable pairs, 40 reasoned not_applicable pairs, checksum parity verified for every applicable pair, published `benchmarks/results/latest/summary.md`, `summary.csv`, and `results.json`, and full `./scripts/test.sh verify` passed with docs 68/68, adequacy 100/100, stability 134/134, backend 32/32, TSan 6/6, and examples 1266/1266.
Task: task-207

- Catalog: 321 unique categories covering all 16 domains with explicit applicability partitions.
- Targets: Nevaarize, C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT, and Node.js all built and executed inside the 50 percent free-capacity Docker sandbox.
- Parity: every applicable category and target pair produced identical checksums across all three rounds; runtime startup probes measured wall-clock milliseconds with checksum 0.
- Non-applicable declarations: 40 pairs carry explicit reasons for missing synchronous thread spawning in LuaJIT, PHP CLI, and Node.js, and missing standard-library JSON in C, C++, Rust, Zig, and LuaJIT.
- Outputs: `benchmarks/results/latest/summary.md`, `benchmarks/results/latest/summary.csv`, `benchmarks/results/latest/results.json`.

## Timeline

- 2026-12-23T08:34:25+07:00: goal created and registered as G001 in active status.
- 2026-12-23T09:50:21+07:00: implemented and verified the 321-category benchmark catalog, nine checksummed target implementations, catalog audit, rotating-round runner, self-tests, and published baseline results; 2849 measured pairs and 40 reasoned not_applicable pairs passed checksum parity.
- 2026-12-23T09:56:19+07:00: full ./scripts/test.sh verify passed with goals audit, benchmark catalog audit and self-test, docs 68/68, language hygiene 3/3, adequacy 100/100, stability 134/134, backend 32/32, TSan 6/6, and examples 1266/1266; working tree clean before closure commit.
