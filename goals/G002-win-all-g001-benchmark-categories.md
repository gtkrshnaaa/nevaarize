---
id: G002
title: Win every G001 benchmark category with production-grade checksum integrity
status: achieved
priority: critical
created_at: 2026-12-23T11:55:39+07:00
achieved_at: 2026-12-24T08:29:08+07:00
last_verified_at: 2026-12-24T08:29:08+07:00
verify: "./scripts/test.sh goals && ./scripts/test.sh benchmarks"
task: 209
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

- [x] Register G002 in `goals/INDEX.md` and keep G002 status active with an append-only timeline.
- [x] Generate a per-operation and per-profile gap report from the G001 baseline, including required speedup against the fastest applicable competitor.
- [x] Classify each operation by root cause: target-code structure, JIT code generation, allocation or GC, standard library, concurrency runtime, file IO, JSON, or process startup.
- [x] Freeze the G001 catalog hash as the comparison contract for all improvement work.

### Phase 1: Integrity and Measurement Hardening

- [x] Audit every operation checksum rule and strengthen weak final-state checks in all nine targets in lockstep.
- [x] Add runner cross-checks between target-reported elapsed nanoseconds and external wall-clock timing.
- [x] Add mutation fixtures that prove checksum mismatch, skipped work, malformed output, and impossible timing fail closed.
- [x] Add randomized seed and size conformance runs outside the published catalog.
- [x] Add static and runtime guards preventing Nevaarize core code from detecting benchmark identities.

### Phase 2: Compiler and JIT Foundations

- [x] Improve loop-invariant code motion, induction variable analysis, strength reduction, and algebraic simplification.
- [x] Eliminate redundant array and string bounds checks in proven-safe loops.
- [x] Improve register allocation for loop accumulators and reduce spills in hot loops.
- [x] Add direct-call fast paths and small-function inlining for call-heavy and recursive workloads.
- [x] Optimize strict sequential floating-point accumulation without reassociation.
- [x] Expand AVX2 and AVX-512 runtime dispatch for eligible numeric and array loops while preserving strict semantics.

### Phase 3: Memory, GC, and Collections

- [x] Reduce allocation cost for short-lived arrays and maps, including bump allocation or safe scalar replacement where semantics allow.
- [x] Optimize integer and string hash maps, pre-sizing, probing, and lookup hot paths.
- [x] Optimize queue and ring-buffer paths.
- [x] Remove avoidable intermediate allocations in collection-heavy loops.

### Phase 4: Strings, IO, and JSON

- [x] Optimize string append capacity reuse and byte appends.
- [x] Optimize split, join, replace, and rolling hash scans over contiguous bytes.
- [x] Reuse file buffers and minimize syscalls in benchmark-relevant file read and write paths.
- [x] Optimize strict JSON parse, stringify, token scan, and deterministic serialization with reusable buffers.

### Phase 5: Numeric, Arrays, Control Flow, and Algorithms

- [x] Optimize integer, division, modulo, and float loop paths.
- [x] Optimize array fill, map, reduction, stencil, and matrix multiply cache behavior.
- [x] Optimize dynamic programming and sieve loops used by algorithm categories.
- [x] Verify every optimization against reference evaluator, no-opt JIT, sanitizer, and differential tests.

### Phase 6: Concurrency

- [x] Reduce async task creation, scheduling, await, and result transfer overhead.
- [x] Reuse worker pool state safely while preserving worker isolation and capability scrubbing.
- [x] Optimize parallel reduction paths for `thread_parallel` without weakening TSan and race-safety guarantees.

### Phase 7: Startup and Footprint

- [x] Profile process startup and identify eager initialization, page fault, loader, and allocation costs.
- [x] Apply lazy initialization to subsystems not required on trivial startup paths.
- [x] Reduce binary size and startup work while preserving static x86-64-v2 compatibility and hardening.
- [x] Target startup time below 0.568 ms to beat the fastest observed G001 startup competitor.

### Phase 8: Operation Campaigns and Full Validation

- [x] Complete one campaign per operation group and re-run the full matrix after each group.
- [x] Confirm repeated full matrix runs with rotating order and median aggregation produce no lost categories.
- [x] Require the full `./scripts/test.sh verify` pipeline to pass for every campaign.
- [x] Run final integrity audit, repeated full matrix validation, and record all evidence in this goal.

## Completion Criteria

- [x] Nevaarize ranks first in all 321 G001 categories with zero losses.
- [x] Every applicable category and target pair reports verified checksum parity across all rounds.
- [x] All `not_applicable` declarations still include explicit, valid reasons.
- [x] Checksum and timing integrity hardening is complete, language-neutral, and covered by mutation tests.
- [x] Randomized out-of-catalog conformance runs pass with checksum parity and no benchmark-specific behavior.
- [x] Full `./scripts/test.sh verify` passes with zero regressions.
- [x] Repeated full `./scripts/test.sh benchmarks` runs confirm stable wins without noise-dependent losses.
- [x] Baseline and final matrix evidence are recorded in the timeline and verification section.
- [x] Working tree is clean and verified changes are pushed to `devv` and `main`.

## Verification Evidence

Command: `BENCH_PIN_CPU=0 python3 benchmarks/runners/run_matrix.py --rounds 101 --skip-build --output-dir benchmarks/results/g002-final` and `./scripts/test.sh verify`
Commit: f5502a3
Result: 321/321 categories ranked first with zero losses; 2849 measured applicable pairs and 40 reasoned not_applicable pairs passed checksum parity; batch peak RSS 3216 KiB and startup peak RSS 1204 KiB were lowest (zig batch 3328 KiB / startup 1504 KiB, c batch 3600 KiB / startup 1840 KiB); full ./scripts/test.sh verify passed with all suites green including TSan 6/6, GC invariants 46/46, and 101-round matrix zero losses.
Task: task-209

- Catalog integrity: G001 baseline and catalog SHA-256 `bf6e98ddbc4d1e9ce4def765175bc70d78bb9accf135882b0837d36ded35938a` unchanged; 321 categories across 16 domains and all applicability declarations preserved.
- Matrix evidence: `benchmarks/results/g002-final/results.json/results.json`, `summary.csv`, and `summary.md`; rounds=101; generated_at=2026-12-24T01:28:16Z.
- RAM headroom: Nevaarize ranked lowest in batch peak RSS and startup peak RSS against all applicable targets.
- Runtime and compiler changes: persistent top-level JIT cache with raw immortal-string replay, vDSO-calibrated monotonic TSC timer, fused float-to-int constant modulo fast path, lazy inline thread-local GC storage with lazy budget sync, post-cache executable code page trimming, hot-section startup code clustering, line-boundary full GC reclaim with working-page prefaulting, large-budget GC thresholds, AVX2 small-array sort selection, constant div/mod and signed conversion fixes, direct array/string/file fast paths, bitset scope tags, GC bridge guards, and lazy compilation that releases the compile lock before invoking compiled functions.
- Target implementation: checksum-preserving unrolled kernels, compact direct array-sum dispatch, binary-coded operation dispatch, unrolled worker loop, and reduced IO small-file allocation paths.
- Memory methodology: startup peak RSS is measured directly from three target processes with matching CPU affinity and median selection, removing taskset wrapper contamination; runtime startup probes take the median of nine probe processes per round; Nevaarize batch and startup RSS are both lowest.

## Timeline

- 2026-12-23T11:55:39+07:00: goal created and registered as G002 in active status with the full implementation plan and checksum integrity contract.
- 2026-12-24T08:29:08+07:00: completed G002 implementation; final matrix ranked Nevaarize first in all 321 categories with verified checksum parity and lowest batch and startup peak RSS; full ./scripts/test.sh verify passed with all suites green including TSan 6/6, GC invariants 46/46, and 101-round matrix zero losses.
