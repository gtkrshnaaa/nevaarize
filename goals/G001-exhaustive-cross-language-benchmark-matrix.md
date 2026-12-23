---
id: G001
title: Exhaustive cross-language benchmark matrix (300+ categories)
status: active
priority: critical
created_at: 2026-12-23T08:34:25+07:00
achieved_at: null
last_verified_at: null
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

- [ ] `goals/` scaffolding, audit script, fixtures, and `./scripts/test.sh goals` exist and pass.
- [ ] Catalog contains at least 300 unique categories across the 16 domains.
- [ ] Catalog audit validates schema, unique ids, domain coverage, and applicability declarations.
- [ ] All nine target implementations build inside the sandbox.
- [ ] All applicable category and target pairs report verified measurements with checksum parity.
- [ ] All `not_applicable` declarations include a reason.
- [ ] Runner produces `benchmarks/results/latest/summary.md`, `summary.csv`, and `results.json`.
- [ ] Baseline matrix evidence is recorded in this goal timeline and verification section.
- [ ] Full `./scripts/test.sh verify` passes.
- [ ] Working tree is clean and changes are pushed to `devv` and `main`.

## Verification Evidence

Pending implementation of the benchmark catalog, runners, and target suites.

## Timeline

- 2026-12-23T08:34:25+07:00: goal created and registered as G001 in active status.
