---
id: "178"
title: "Add crypto standards and ISO-8601 time interoperability"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add crypto standards and ISO-8601 time interoperability

## Description
Add standards-interoperability primitives required by real product APIs and logs: SHA-512 hashing, HMAC-SHA-512, PBKDF2-HMAC-SHA-512, HKDF-SHA-256 derivation, base64url encoding in `crypto`; and strict RFC 3339/ISO-8601 UTC timestamp parsing/formatting with fractional milliseconds and timezone offsets in `time`.

## Acceptance Criteria
- [x] `crypto` adds `SHA512`/`SHA512Hex`, `HMACSHA512`/`HMACSHA512Hex`, `PBKDF2HMACSHA512`/`PBKDF2HMACSHA512Hex`, `HKDFSHA256(ikm, salt, info, length)`, `Base64UrlEncode`, and `Base64UrlDecode` with strict argument/canonical-encoding validation
- [x] `time` adds `parseIso8601(text)` returning epoch milliseconds UTC or `-1` on malformed/out-of-range input, and `formatIso8601(epochMs)` returning `YYYY-MM-DDTHH:MM:SS.mmmZ`; parser validates calendar/leap-year/offset rules and supports `Z` or `+/-HH:MM` offsets
- [x] Grammar registry, JIT bridges/dispatch, evaluator crypto dispatch, embedded docs, and validator fixture expose new methods with JIT/no-opt/evaluator parity for crypto and JIT coverage for time
- [x] `tests/stdlib` fixtures cover NIST/RFC vectors, roundtrips, invalid encodings/keys/date ranges, and timezone offset conversion; `scripts/test.sh stdlib` passes and docs counts are updated
- [x] Docs (`docs/stdlib/crypto.md`, `time.md`, README, internals plan, embedded docs) document contracts and limits
- [x] Targeted suites and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `tests/stdlib/run_stdlib_expansion_tests.py`: `9/9` checks passed; new crypto standards and ISO-8601 time checks validate FIPS 180-4 SHA-512 ("abc"/empty), RFC 4231 HMAC-SHA-512, RFC 8018 PBKDF2-HMAC-SHA-512, RFC 5869 HKDF-SHA-256, base64url canonical vectors/random roundtrips/rejections, ISO-8601 parsing with fractional seconds and positive/negative offsets, leap-year handling, roundtrip formatting, and malformed date/time/offset rejection.
- Cross-suite targeted checks: docs `68/68`, validator `42/42`, sandbox `8/8`, product `28/28`, orchestrator `17/17`, harness suite passed, adequacy `100/100`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `9/9`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Standard vectors: FIPS 180-4 SHA-512, RFC 4231 HMAC-SHA-512, RFC 5869 HKDF-SHA-256, RFC 4648 Section 5 base64url, RFC 3339 timestamps
- Keep proof-of-work limits bounded (PBKDF2 iterations `1..2000000`, derived length `0..1024`, HKDF output `0..1024`)
