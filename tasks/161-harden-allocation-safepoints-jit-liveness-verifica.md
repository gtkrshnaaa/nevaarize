---
id: "161"
title: "Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates"
type: "hardening"
status: "in-progress"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates

## Description
Harden allocation safepoints, JIT liveness verification, networking, float semantics, and adversarial gates

## Acceptance Criteria
- [ ] Every allocating runtime/stdlib bridge wrapper enters deferred collection through `JITExecutionGuard`; mechanical bridge audit passes
- [ ] Safepoints force collection when live bytes reach budget headroom (`liveBytes >= byteBudget / 8`), and dead temporary slots are zeroed at statement boundaries
- [ ] `--verify-jit` checks per-prologue frame-root metadata, safepoint trampoline patches, and safepoint call patches before executable mapping
- [ ] Dependency-free resolver replaces glibc `getaddrinfo`/`gethostbyname`/`getnameinfo`; static release link emits no glibc NSS warnings
- [ ] Resolver integration tests cover numeric IPv4, `/etc/hosts` case and trailing dot, UDP DNS A, NXDOMAIN, and HTTP localhost
- [ ] Strict sequential IEEE-754 float accumulation is the default in optimized JIT, no-opt JIT, and evaluator; reassociation requires `NEVAARIZE_FLOAT_REASSOC=1`
- [ ] Failure injection covers dead temp-slot liveness under a 256KB budget, catchable helper OOM for string repeat/split, AI, JSON, map growth, RLIMIT_AS mmap failure, and call-depth boundary
- [ ] Runtime contract, networking docs, internals docs, and README updated for new semantics and gates
- [ ] `./scripts/test.sh verify` exits 0 with adequacy 100/100, differential 10000/10000, full example corpus green under stress-GC/ASan/UBSan, Valgrind clean, and TSan async suite clean

## Verification Evidence
- Pending final verification run.

## Context / Notes
- Zero external dependencies and no syntax design changes; only stdlib/runtime/JIT/tests/docs changes.
- Branch `devv`; in-stride commits reference `task-161`.
