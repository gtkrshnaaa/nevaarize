---
id: "177"
title: "Expand production stdlib concurrency crypto and durable IO"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Expand production stdlib concurrency crypto and durable IO

## Description
Strengthen the Nevaarize standard library in the highest-leverage production backend directions: concurrency ergonomics in `sync`, authenticated encryption in `crypto`, and durable atomic file writes in `io`. Add deterministic regression tests and documentation synchronized across canonical stdlib docs, README, internals, and embedded terminal docs.

## Acceptance Criteria
- [x] `sync` gains read-write locks (`rwlockCreate`, `rwlockLockRead`, `rwlockLockWrite`, `rwlockUnlockRead`, `rwlockUnlockWrite`, `rwlockFree`, `rwlockIsLocked`) and wait groups (`waitGroupCreate`, `waitGroupAdd`, `waitGroupDone`, `waitGroupWait`, `waitGroupCount`, `waitGroupFree`) with handle caps, invalid-handle fail-closed behavior, and async-safe blocking semantics
- [x] `crypto` gains RFC 8439 ChaCha20-Poly1305 AEAD (`ChaCha20Poly1305Encrypt`, `ChaCha20Poly1305Decrypt`) with key/nonce/length validation, 16 MiB payload ceiling, ciphertext+tag output format, constant-time tag verification, tamper/wrong-key/wrong-AAD rejection, and JIT/evaluator parity
- [x] `io` gains `WriteFileAtomic(path, content)` using same-directory temp file, fsync, atomic rename, parent directory fsync, capability enforcement, and shared durable helper reused by the job store
- [x] Grammar registry, JIT bridge/dispatch, evaluator dispatch, embedded module summaries, and validator fixtures expose all new methods
- [x] New deterministic `tests/stdlib/run_stdlib_expansion_tests.py` covers concurrency behavior, RFC 8439 vectors/roundtrips/tamper failures, atomic write durability/overwrite/capability denial, invalid handle/argument paths, and docs method coverage; wired into `scripts/test.sh stdlib`, `all`, `verify`, and `help`
- [x] Docs (`docs/stdlib/sync.md`, `crypto.md`, `io.md`, README, internals verification plan, embedded docs) updated with contracts, limits, and verification counts
- [x] Targeted sufficiency suites and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `tests/stdlib/run_stdlib_expansion_tests.py`: `7/7` checks passed across JIT, no-opt JIT, and evaluator modes, covering read-write lock/wait-group concurrency semantics, RFC 8439 ChaCha20-Poly1305 encryption/decryption vector, random-size roundtrips, tamper/wrong-key/wrong-AAD/short-tag/bad-key/bad-nonce rejection, atomic write overwrite/cleanup/capability denial, grammar validation, and canonical documentation markers.
- Cross-suite targeted checks: docs `68/68`, validator `42/42`, sandbox `8/8`, product `28/28`, orchestrator `17/17`, harness suite passed, adequacy `100/100`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `7/7`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Target modules: existing 18-module set; no new stdlib module count change
- Tests: `tests/stdlib/run_stdlib_expansion_tests.py` with NVA fixtures under `tests/stdlib/`
- Keep pure C++26 stdlib-only dependency policy and zero external dependencies
