---
id: "205"
title: "Replace unverified battle benchmark with checksummed workloads and optimize JIT hot loops"
type: "feature"
status: "done"
created_at: "2026-12-23"
updated_at: "2026-12-23"
---

# [Feature] Replace unverified battle benchmark with checksummed workloads and optimize JIT hot loops

## Description
Replace unverified battle benchmark loops with checksummed workloads and optimize JIT hot loops for production-representative speed.

## Acceptance Criteria
- [x] Confirm unchecksummed Integer Add and Struct Access battle loops are not production-valid
- [x] Replace all language battle benchmarks with checksum-verified equivalent workloads
- [x] Make every language script fail closed on checksum mismatch
- [x] Optimize register-pinned struct field accesses to static offsets
- [x] Optimize checksummed integer accumulator and struct accumulator counted loops
- [x] Add deterministic torture coverage for optimized loop shapes and fallback paths
- [x] Refresh strict-default and opt-in benchmark reports and documentation
- [x] Pass full `./scripts/test.sh verify` with performance and sanitizer gates green

## Findings
- `languagebench/bench_nevaarize.nva` previously measured bare counter increments and an overwritten struct field with no observable checksum. The JIT could skip or block-collapse the counter-only loop and eliminate observable work, producing inflated 25B Integer Add and 103B Struct Access results that do not represent production workloads.
- Checksummed Integer Add (`acc += i & 65535`), length-checked String Concat, length/last-value-checked Array Push, bounded Double Arith, and accumulated Struct Access (`o.val = i; total += o.val`) prevent dead-code and closed-form collapse.

## Implementation
- `core/src/jit/jit_expr.cpp` and `core/src/jit/jit_stmt.cpp`: static struct field offsets now apply to register-pinned local object variables as well as stack locals. Previously a dynamically pinned object fell into the slow runtime `jit_struct_get_field_ptr` lookup path.
- Added specialized counted fast loops for:
  - `acc = acc + i` and `acc = acc + (i & mask)` with block sum `8*x + 28`, wrap check for masked counters, and scalar fallback on tail or wrap boundaries.
  - `o.val = i` / `o.val = i * mul` followed by `total = total + o.val` with block unrolling, runtime struct/int type guard, static field offset, and scalar fallback for non-struct or non-int total.
- All language battle scripts now compute and verify checksums/final state and exit non-zero on mismatch. Nevaarize validation is in `languagebench/bench_nevaarize.nva`.
- Added `tests/torture/verified_hot_loop_torture.nva` covering masked wrap, small-mask fallback, unmasked, tails, struct accumulators, multiplied struct values, invalid struct receiver catch, and zero-iteration loops.
- Refreshed `languagebench/battle_report_strict.txt`, `languagebench/battle_report.txt`, and benchmark documentation.

## Verification Evidence
- Strict checksummed battle on the sandbox: Nevaarize Integer Add `16.29B` ops/sec (Zig `15.79B`, Rust `7.19B`, C++ `7.22B`), Double Arith `2.09B`, String Concat `2.91B`, Array Push `826M`, Struct Access `4.07B` (best other `~2.09B`), Peak RAM `7,468 KB`.
- All language benchmark scripts printed `[PASS] verify ...`; mismatch would terminate non-zero.
- `bench_verified.nva`: checksummed Integer Add reached `13.96B` ops/sec and Struct Access reached `2.67B` ops/sec (previously `24.6M` ops/sec before static struct fast path), with all 10 checksums valid.
- `tests/torture/verified_hot_loop_torture.nva` passes with `--verify-jit` parity; torture suite `14/14` passes on release, stress-GC, ASan/LSan, and UBSan.
- `./scripts/test.sh verify` passed with `VERIFY_RC=0`, docs `68/68`, performance `4/4`, adequacy `100/100`, stability `134/134`, backend `32/32`, TSan `6/6`, and examples `1266/1266` across release, stress-GC, ASan/LSan, and UBSan.

## Context / Notes
- Target files: `core/src/jit/jit_expr.cpp`, `core/src/jit/jit_stmt.cpp`, `languagebench/*`, `tests/torture/verified_hot_loop_torture.nva`, benchmark docs and reports.
- Dependencies: None.
