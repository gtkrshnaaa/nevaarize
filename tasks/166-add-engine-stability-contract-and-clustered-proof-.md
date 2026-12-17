---
id: "166"
title: "Add engine stability contract and clustered proof gate"
type: "test"
status: "done"
created_at: "2026-12-17"
updated_at: "2026-12-17"
---

# [Test] Add engine stability contract and clustered proof gate

## Description
Make the engine stability guarantee concrete and provable with a dedicated test runner and fixtures. Stability means valid programs succeed with no engine fault markers across execution modes, invalid user programs fail cleanly with diagnostics, resource exhaustion fails deterministically or raises catchable errors, and engine internals never panic, trap, leak, corrupt GC state, or diverge from reference semantics.

## Acceptance Criteria
- [x] Add stability corpus fixtures for valid engine behavior, user-error rejection, and resource-boundary handling
- [x] Add `tests/stability/run_stability.py` with clustered checks for semantic parity, engine fault isolation, resource failures, stress-GC, sanitizer cleanliness, and differential parity
- [x] Add `stability` command to `scripts/test.sh` and include it in full `verify` pipeline
- [x] Document the stability contract and evidence layers in `docs/internals/stability-contract.md` and link from README/testing docs
- [x] Run stability gate and full `./scripts/test.sh verify` green, commit, and push `devv`

## Context / Notes
- Target files: `tests/stability/`, `scripts/test.sh`, `docs/internals/stability-contract.md`, `README.md`, `docs/internals/testing-and-hardening-plan.md`
- Dependencies: existing release, stress-GC, ASan, UBSan binaries and failure-injection/differential harnesses

## Verification Evidence
- `./scripts/test.sh stability`: `81/81` checks passed across valid-semantic-parity `28/28`, user-error-isolation `20/20`, resource-contract `18/18`, stress-and-sanitizers `12/12`, differential-parity `1/1`, and regression-and-backend `2/2`.
- The new gate caught a real engine leak on the tensor shape-mismatch longjmp error path (51 bytes under ASan/LSan); fixed by formatting tensor shape and array-index errors into stack buffers before raising.
- Full `./scripts/test.sh verify`: `VERIFY_RC=0`, adequacy `100/100`, backend `26/26`, failure injection `10/10` plus ASan `4/4`, stability `81/81`, all sanitizer/fuzz/Valgrind/TSan/example gates green.
