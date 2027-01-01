---
id: "161"
title: "Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates"
type: "hardening"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates

## Description
Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates

## Acceptance Criteria
- [x] Every allocating runtime/stdlib bridge wrapper enters deferred collection through `JITExecutionGuard`; mechanical bridge audit passes
- [x] Safepoints force collection when live bytes reach budget headroom (`liveBytes >= byteBudget / 8`), and dead temporary slots are zeroed at statement boundaries
- [x] `--verify-jit` checks per-prologue frame-root metadata, safepoint trampoline patches, and safepoint call patches before executable mapping
- [x] Dependency-free resolver replaces glibc `getaddrinfo`/`gethostbyname`/`getnameinfo`; static release link emits no glibc NSS warnings
- [x] Resolver integration tests cover numeric IPv4, `/etc/hosts` case and trailing dot, UDP DNS A, concurrent async DNS lookups, NXDOMAIN, and HTTP localhost
- [x] Strict sequential IEEE-754 float accumulation is the default in optimized JIT, no-opt JIT, and evaluator; reassociation requires `NEVAARIZE_FLOAT_REASSOC=1`
- [x] Failure injection covers dead temp-slot liveness under a 256KB budget, catchable helper OOM for string repeat/split, AI, JSON, map growth, RLIMIT_AS mmap failure, and call-depth boundary
- [x] Runtime contract, networking docs, internals docs, and README updated for new semantics and gates
- [x] `./scripts/test.sh verify` exits 0 with adequacy 100/100, differential 10000/10000, full example corpus green under stress-GC/ASan/UBSan, Valgrind clean, and TSan async suite clean

## Verification Evidence
- `./scripts/test.sh verify` exited 0 on Ubuntu 26.04.1 LTS inside the resource-capped Docker sandbox (50% free CPU/RAM budget).
- Mechanical invariants: GC invariants 41/41; codegen invariants 13/13; bridge audit 96 allocating bridge entrypoints guarded with no legacy conservative GC or glibc resolver tokens remaining.
- Adequacy rate: 100/100 (`semantics-and-differential-oracle` 64/64, `resource-policy-and-oom-safety` 5/5, `universality-witnesses` 8/8, `http-hardening-and-concurrency` 5/5, `regression-and-portability` 8/8); differential 10000/10000 checked without mismatch in 61.22s; adversarial matrix 16/16 mode-program checks across JIT optimized, no-opt JIT, evaluator oracle, and stress-GC, plus `--verify-jit` parity.
- Strict float default: `float-contract` passes in all four execution modes; manual probe confirmed `NEVAARIZE_FLOAT_REASSOC=1` is required for accumulator reassociation and the benchmark note documents that opt-in setting.
- Dependency-free resolver: 8/8 checks passed for numeric IPv4, `/etc/hosts` case/trailing-dot matching, UDP DNS A, four concurrent async DNS lookups (delta=4 queries observed), NXDOMAIN clean failure, and HTTP localhost; static release link is clean and the audit bans `getaddrinfo`/`gethostbyname`/`getnameinfo`/`netdb.h`.
- Failure injection: 10/10 checks on release and stress-GC binaries plus 4/4 on ASan/LSan, covering 256KB-budget discarded-temporary liveness, catchable helper OOM for string repeat, AI, split, and JSON parse, map growth OOM, RLIMIT_AS mmap failure, and call-depth boundary.
- Golden/negative/torture suites: 23/23 on release, stress-GC, ASan/LSan, and UBSan binaries.
- Full example corpus: 1265/1265 under stress-GC with `NEVAARIZE_GC_VERIFY=1` (15.86s), 1265/1265 under ASan/LSan (30.91s), 1265/1265 under UBSan (11.53s), and 1265/1265 under the release runner.
- Valgrind: torture fixture `ERROR SUMMARY: 0 errors from 0 contexts`; dedicated `./scripts/test.sh examples-valgrind` gate on the final dynamic build passed 1264/1264 examples in 697.70s. `examples/concurrentStress.nva` is excluded from Valgrind due to its multi-billion-iteration runtime and passed under release, stress-GC, ASan/LSan, and UBSan gates.
- ThreadSanitizer: `tests/golden/07_async_concurrency.nva` and `tests/torture/recursion_and_async_torture.nva` pass with no TSan reports.
- Seeded frontend, JIT, and JSON fuzz gates run for 30s each with seed 2026 and complete without crashes or leaks.
- Generated verification report diff and fuzz corpus artifacts were cleaned after verification; working tree clean before task close.

## Context / Notes
- Zero external dependencies and no syntax design changes; changes are limited to runtime/JIT/stdlib/tests/docs.
- Branch `devv`; all task commits reference `task-161`.
- Added resolver module files: `core/stdlib/include/resolver.hpp`, `core/stdlib/src/resolver.cpp`, `resolver_hosts.cpp`, `resolver_dns.cpp`.
