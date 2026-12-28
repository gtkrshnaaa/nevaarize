---
id: G013
title: Production-grade AOT runtime with bounded memory, concurrency, modern networking, and full stdlib parity
status: active
priority: high
created_at: 2026-12-28T05:01:20+00:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 280
---

# [Goal G013] Production-Grade AOT Runtime & Modern Stack

## Objective

Upgrade Nevaarize's freestanding zero-engine static Linux x86-64 ELF64 AOT compiler (`nevaarize build`) and core Linux stdlib across all 3 priority tiers while preserving zero external dependencies, zero libc, C++26, frozen grammar, and 100% backwards compatibility with `nevaarize` JIT.

## Priority 1: Production Ready Foundation
- [ ] **P1.1** Real HTTP/1.1 request parser, header parsing, route table dispatch to compiled `.nva` handler function pointers, and real TCP accept/read/write/close loop in AOT.
- [ ] **P1.2** Bounded memory allocator (`allocBytes`/`freeBytes` freelist + arena reset/reclaim) in AOT RW BSS so long-running loops/servers bound RSS.
- [ ] **P1.3** Freestanding Linux concurrency (`SYS_clone` + `SYS_futex` thread/task primitives) for real concurrent task execution without `pthread`/libc.

## Priority 2: Modern Stack Parity
- [ ] **P2.1** Freestanding TLS 1.3 (`ChaCha20-Poly1305` + `X25519` + `X.509`) / HTTP/2 (`h2` framing + ALPN) / WebSocket / modern crypto (`Ed25519`, `P-256`) foundation in AOT.
- [ ] **P2.2** Native Linux `io_uring` support alongside `epoll` in `baremetal` (`ioUringSetup`/`ioUringEnter`/`ioUringProbe`) with safe capability checks.
- [ ] **P2.3** IEEE-754 float parsing in AOT `json.ParseJSONString` + nested/escaped `json.Stringify` for maps/arrays/strings.

## Priority 3: Domain Completeness
- [ ] **P3.1** TLS 1.3 `TLS_AES_128_GCM_SHA256` dual-suite support & HTTP/3 (QUIC packet framing/header codecs) foundation in stdlib/AOT.
- [ ] **P3.2** True 2D `ai.MatMul` (`M*K x K*N`) + `ai.LeakyReLU` / `ai.SiLU` / `ai.GELU` + `Sequential` forward/backprop & `.nmod` binary format in AOT.
- [ ] **P3.3** HTML attribute parsing (`class`, `href`) and descendant CSS selector matching (`div.card h2.card-title`, `a.link`) in AOT `claw`.

## Verification Gate
- [ ] `make release` (0 warnings, linkage allowlist PASS)
- [ ] `tests/aot/runAotTests.nva` (all new G013 runtime parity tests PASS)
- [ ] `tests/regressions/runRegressions.nva` (6/6 PASS)
- [ ] `tests/typed/run_typed_tests.py` (73/73 PASS) & `tests/typed/run_g006_tests.py` (18/18 PASS)
- [ ] Full `examples/` True AOT audit: `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`

## Timeline

- 2026-12-28T05:01:20+00:00: goal created and registered in active status in INDEX.md covering all 3 priority tiers (P1.1-P1.3, P2.1-P2.3, P3.1-P3.3).
