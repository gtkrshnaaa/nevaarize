---
id: "163"
title: "Add backend crypto and token primitives to stdlib with RFC vectors"
type: "feature"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Add backend crypto and token primitives to stdlib with RFC vectors

## Description
Add dependency-free backend security primitives for authentication, token generation, and password/token verification to the Nevaarize standard library without syntax changes or external dependencies. TLS termination remains at the audited reverse-proxy boundary.

## Acceptance Criteria
- [x] New `crypto` stdlib module implemented in pure C++26 with zero external dependencies and documented in `docs/stdlib/crypto.md`
- [x] `crypto.SHA256` / `SHA256Hex` implement FIPS 180-4 SHA-256 and pass standard vectors (`""`, `"abc"`, multi-block input)
- [x] `crypto.HMACSHA256` / `HMACSHA256Hex` implement RFC 2104 HMAC and pass RFC 4231 vectors
- [x] `crypto.PBKDF2HMACSHA256` / `PBKDF2HMACSHA256Hex` implement RFC 8018 PBKDF2 with bounded iterations/length and pass standard vectors
- [x] `crypto.RandomBytes` uses Linux `getrandom` with `/dev/urandom` fallback, rejects invalid lengths, and returns fresh unpredictable bytes
- [x] `crypto.ConstantTimeEqual`, `HexEncode`, `HexDecode`, `Base64Encode`, and `Base64Decode` validate inputs strictly and reject malformed data with catchable errors
- [x] Module is wired into JIT dispatch, grammar checker known-module/method metadata, and reference evaluator oracle with parity
- [x] Deterministic golden test and backend gate cover RFC vectors, base64/hex roundtrips, constant-time mismatch cases, invalid input rejection, and random bytes; adequacy stays `100/100`
- [x] Full `./scripts/test.sh verify` passes with existing Linux x86-64, zero-external-dependency, and zero-syntax-change guarantees

## Verification Evidence
- `./scripts/test.sh verify` exited 0 on Ubuntu 26.04.1 LTS inside the resource-capped Docker sandbox.
- Golden suite `9/9` passed on release, stress-GC, ASan/LSan, and UBSan; `tests/golden/09_crypto_primitives.nva` passed all modes including `--verify-jit` optimized/no-opt/reference-evaluator parity (`exit=0, bytes=660`).
- Backend gate `26/26` passed including crypto RFC vectors (`SHA256`, `HMACSHA256`, `PBKDF2HMACSHA256` equivalent outputs), hex/base64 roundtrips, constant-time comparisons, secure random length and uniqueness, invalid hex/base64/iteration/length error paths, and JIT/evaluator output parity.
- Adequacy rate `100/100`; backend category `26/26` checks (`20/20` weight); differential `10000/10000` checked without mismatch in 55.67s.
- Invariants: GC `41/41`, codegen `13/13`, bridge audit `108` allocating entrypoints guarded including all crypto bridge allocations with no banned legacy/resolver tokens.
- Resolver `8/8`; failure injection `10/10` release/stress-GC and `4/4` ASan; adversarial matrix `16/16`; `--verify-jit` parity passed.
- Full example corpus `1266/1266` under stress-GC (`12.50s`), ASan/LSan (`24.11s`), UBSan (`8.80s`), and release runner; Valgrind torture fixture `0 errors`; `./scripts/test.sh valgrind examples/backend/resilientService.nva` reported `0 errors from 0 contexts`, `in use at exit: 0 bytes in 0 blocks`; TSan async suites and seeded fuzzers passed.

## Context / Notes
- New files: `core/stdlib/include/crypto.hpp`, `core/stdlib/src/crypto.cpp`, `core/src/jit/jit_crypto_bridge.cpp`, `docs/stdlib/crypto.md`, `tests/golden/09_crypto_primitives.nva`.
- Zero external dependencies and zero syntax changes; all underscore-free public method names comply with the No-Underscore Policy.
- Not in scope: TLS handshake, certificate validation, signature schemes, symmetric encryption, database protocols.
