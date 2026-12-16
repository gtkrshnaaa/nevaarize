---
id: "163"
title: "Add backend crypto and token primitives to stdlib with RFC vectors"
type: "feature"
status: "in-progress"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Add backend crypto and token primitives to stdlib with RFC vectors

## Description
Add dependency-free backend security primitives for authentication, token generation, and password/token verification to the Nevaarize standard library without syntax changes or external dependencies. TLS termination remains at the audited reverse-proxy boundary.

## Acceptance Criteria
- [ ] New `crypto` stdlib module implemented in pure C++26 with zero external dependencies and documented in `docs/stdlib/crypto.md`
- [ ] `crypto.SHA256` / `SHA256Hex` implement FIPS 180-4 SHA-256 and pass standard vectors (`""`, `"abc"`, multi-block input)
- [ ] `crypto.HMAC_SHA256` / `HMAC_SHA256Hex` implement RFC 2104 HMAC and pass RFC 4231 vectors
- [ ] `crypto.PBKDF2_HMAC_SHA256` / `PBKDF2_HMAC_SHA256Hex` implement RFC 8018 PBKDF2 with bounded iterations/length and pass standard vectors
- [ ] `crypto.RandomBytes` uses Linux `getrandom` with `/dev/urandom` fallback, rejects invalid lengths, and returns fresh unpredictable bytes
- [ ] `crypto.ConstantTimeEqual`, `HexEncode`, `HexDecode`, `Base64Encode`, and `Base64Decode` validate inputs strictly and reject malformed data with catchable errors
- [ ] Module is wired into JIT dispatch, grammar checker known-module/method metadata, and reference evaluator oracle with parity
- [ ] Deterministic golden test and backend gate cover RFC vectors, base64/hex roundtrips, constant-time mismatch cases, invalid input rejection, and random bytes; adequacy stays `100/100`
- [ ] Full `./scripts/test.sh verify` passes with existing Linux x86-64, zero-external-dependency, and zero-syntax-change guarantees

## Context / Notes
- New files: `core/stdlib/include/crypto.hpp`, `core/stdlib/src/crypto.cpp`, `core/src/jit/jit_crypto_bridge.cpp`.
- Target docs: `docs/stdlib/crypto.md`, `docs/stdlib/README.md`, `docs/internals/backend-guide.md`.
- Not in scope: TLS handshake, certificate validation, signature schemes, symmetric encryption, database protocols.
