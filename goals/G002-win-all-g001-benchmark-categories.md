---
id: G002
title: Win every G001 benchmark category with production-grade checksum integrity
status: active
priority: critical
created_at: 2026-12-23T11:55:39+07:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh benchmarks"
task: null
---

# [Goal G002] Win Every G001 Benchmark Category With Production-Grade Checksum Integrity

## Objective

Make Nevaarize rank first in every applicable category of the G001 cross-language benchmark matrix: 321 categories across 16 domains against C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT, and Node.js, with zero losses and fully verified checksums.

The G001 baseline reported 1 win and 320 losses on the 321-category matrix. This goal exists to close every gap through production-grade compiler, JIT, runtime, GC, and standard-library improvements rather than benchmark manipulation.

## Scope

- Preserve G001 and its published baseline results as historical evidence. Do not rewrite G001 history or silently replace its results.
- Improve Nevaarize compiler, JIT optimizer, runtime dispatch, GC, allocation, standard library, concurrency runtime, startup path, and idiomatic Nevaarize target implementations.
- Preserve the zero external dependency policy, static Linux x86-64-v2 baseline, AVX2 and AVX-512 runtime dispatch, no grammar or syntax changes, and fail-closed behavior.
- Preserve strict sequential IEEE-754 default semantics. Any opt-in reassociation mode remains explicit and is never used to claim default benchmark wins.
- Keep all git-tracked artifacts, source code, documentation, commit messages, and goal entries strictly in English with no emojis and no em dashes.
- Deliver work through local task files, atomic micro-commits, per-task verification, and append-only goal timelines.

## Baseline

Baseline source: `benchmarks/results/latest/results.json` and G001 closure commit `3238799`.

- Categories: 321 across 16 domains.
- Measured applicable pairs: 2849.
- Declared `not_applicable` pairs with explicit reasons: 40.
- Nevaarize overall rank: 1 win, 320 losses, 0 ties.
- Head-to-head wins: 59 vs Node.js, 29 vs LuaJIT, 23 vs PHP 8 JIT, 4 vs Go, 2 vs Rust, 1 each vs C, C++, and Zig.
- Only overall win: `backend.json_ops.p02`.

## Integrity Contract

- A win means the Nevaarize measurement is better than every applicable target in the same category and round aggregate. Final achievement targets rank first in all 321 categories with a safety margin above measurement noise, targeting at least a 2 percent lead over the nearest applicable competitor where feasible.
- Every target must genuinely perform the workload described by the catalog. Replacing a loop with a closed-form answer, skipping iterations, hardcoding checksums, or caching benchmark outputs is forbidden.
- Core compiler and runtime code must not inspect benchmark file names, operation names, seed values, n values, or benchmark paths to select behavior.
- No catalog change may alter categories, workload formulas, inputs, seeds, units, or checksum rules to favor Nevaarize. Any checksum strengthening must be language-neutral, applied to all targets in lockstep, and documented as benchmark integrity hardening.
- Audit checksum quality for every operation. Where final-state checks are too weak, such as length-only checks for string appends, strengthen them to depend on every required intermediate or output byte and re-run all targets.
- Verify timing integrity by cross-checking self-reported elapsed nanoseconds against external wall-clock measurement and rejecting physically impossible speedups or skipped work.
- Add mutation tests that fail the runner when a target reports a wrong checksum, malformed line, duplicate result, missing result, or suspicious timing.
- Add randomized out-of-catalog seeds and sizes to catch overfitting or seed-specific shortcuts.
- Every performance change must preserve checksum parity and pass full verification. Production-grade changes must never weaken tests, sanitizers, invariants, or fail-closed error paths.
- A benchmark regression after achievement triggers the regressed or repairing lifecycle with a repair task and append-only timeline entry.

## Implementation Plan

### Phase 0: Goal Registration and Gap Analysis

- [ ] Register G002 in `goals/INDEX.md` and keep G002 status active with an append-only timeline.
- [ ] Generate a per-operation and per-profile gap report from the G001 baseline, including required speedup against the fastest applicable competitor.
- [ ] Classify each operation by root cause: target-code structure, JIT code generation, allocation or GC, standard library, concurrency runtime, file IO, JSON, or process startup.
- [ ] Freeze the G001 catalog hash as the comparison contract for all improvement work.

### Phase 1: Integrity and Measurement Hardening

- [ ] Audit every operation checksum rule and strengthen weak final-state checks in all nine targets in lockstep.
- [ ] Add runner cross-checks between target-reported elapsed nanoseconds and external wall-clock timing.
- [ ] Add mutation fixtures that prove checksum mismatch, skipped work, malformed output, and impossible timing fail closed.
- [ ] Add randomized seed and size conformance runs outside the published catalog.
- [ ] Add static and runtime guards preventing Nevaarize core code from detecting benchmark identities.

### Phase 2: Compiler and JIT Foundations

- [ ] Improve loop-invariant code motion, induction variable analysis, strength reduction, and algebraic simplification.
- [ ] Eliminate redundant array and string bounds checks in proven-safe loops.
- [ ] Improve register allocation for loop accumulators and reduce spills in hot loops.
- [ ] Add direct-call fast paths and small-function inlining for call-heavy and recursive workloads.
- [ ] Optimize strict sequential floating-point accumulation without reassociation.
- [ ] Expand AVX2 and AVX-512 runtime dispatch for eligible numeric and array loops while preserving strict semantics.

### Phase 3: Memory, GC, and Collections

- [ ] Reduce allocation cost for short-lived arrays and maps, including bump allocation or safe scalar replacement where semantics allow.
- [ ] Optimize integer and string hash maps, pre-sizing, probing, and lookup hot paths.
- [ ] Optimize queue and ring-buffer paths.
- [ ] Remove avoidable intermediate allocations in collection-heavy loops.

### Phase 4: Strings, IO, and JSON

- [ ] Optimize string append capacity reuse and byte appends.
- [ ] Optimize split, join, replace, and rolling hash scans over contiguous bytes.
- [ ] Reuse file buffers and minimize syscalls in benchmark-relevant file read and write paths.
- [ ] Optimize strict JSON parse, stringify, token scan, and deterministic serialization with reusable buffers.

### Phase 5: Numeric, Arrays, Control Flow, and Algorithms

- [ ] Optimize integer, division, modulo, and float loop paths.
- [ ] Optimize array fill, map, reduction, stencil, and matrix multiply cache behavior.
- [ ] Optimize dynamic programming and sieve loops used by algorithm categories.
- [ ] Verify every optimization against reference evaluator, no-opt JIT, sanitizer, and differential tests.

### Phase 6: Concurrency

- [ ] Reduce async task creation, scheduling, await, and result transfer overhead.
- [ ] Reuse worker pool state safely while preserving worker isolation and capability scrubbing.
- [ ] Optimize parallel reduction paths for `thread_parallel` without weakening TSan and race-safety guarantees.

### Phase 7: Startup and Footprint

- [ ] Profile process startup and identify eager initialization, page fault, loader, and allocation costs.
- [ ] Apply lazy initialization to subsystems not required on trivial startup paths.
- [ ] Reduce binary size and startup work while preserving static x86-64-v2 compatibility and hardening.
- [ ] Target startup time below 0.568 ms to beat the fastest observed G001 startup competitor.

### Phase 8: Operation Campaigns and Full Validation

- [ ] Complete one campaign per operation group and re-run the full matrix after each group.
- [ ] Confirm repeated full matrix runs with rotating order and median aggregation produce no lost categories.
- [ ] Require the full `./scripts/test.sh verify` pipeline to pass for every campaign.
- [ ] Run final integrity audit, repeated full matrix validation, and record all evidence in this goal.

## Completion Criteria

- [ ] Nevaarize ranks first in all 321 G001 categories with zero losses.
- [ ] Every applicable category and target pair reports verified checksum parity across all rounds.
- [ ] All `not_applicable` declarations still include explicit, valid reasons.
- [ ] Checksum and timing integrity hardening is complete, language-neutral, and covered by mutation tests.
- [ ] Randomized out-of-catalog conformance runs pass with checksum parity and no benchmark-specific behavior.
- [ ] Full `./scripts/test.sh verify` passes with zero regressions.
- [ ] Repeated full `./scripts/test.sh benchmarks` runs confirm stable wins without noise-dependent losses.
- [ ] Baseline and final matrix evidence are recorded in the timeline and verification section.
- [ ] Working tree is clean and verified changes are pushed to `devv` and `main`.

## Verification Evidence

Pending implementation. The G001 baseline remains the historical reference until every completion criterion passes.

## Timeline

- 2026-12-23T11:55:39+07:00: goal created and registered as G002 in active status with the full implementation plan and checksum integrity contract.
