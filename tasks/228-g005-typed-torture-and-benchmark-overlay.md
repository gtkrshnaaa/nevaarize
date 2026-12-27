---
id: "228"
title: "G005 typed torture suite, benchmark overlay, and evaluator exception parity"
type: "test"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Test] G005 typed torture suite, benchmark overlay, and evaluator exception parity

## Description
Add a G005 typed torture suite (recursion, deep nested generics, struct mutation, `try/catch` boundary violations, async task loops, typed maps) and a paired dynamic-vs-typed benchmark overlay with checksum parity. Align `eval-oracle` boundary errors with JIT by throwing `ThrownValueSignal` so `try/catch` behaves identically across engines.

## Acceptance Criteria
- [x] Fix `evaluator_part03.inc` to throw `ThrownValueSignal` on runtime typed boundary violations
- [x] Create `tests/typed/run_typed_torture.py` and pass `6/6` across `-grammar` and `--verify-jit`
- [x] Create `tests/typed/run_typed_benchmark.py` and pass `3/3` with checksum parity
- [x] Wire torture and benchmark overlay into `./scripts/test.sh typed`
- [x] Pass `./scripts/test.sh typed` end-to-end

## Verification Evidence
- `./scripts/test.sh build`: clean release build; linkage allowlist verified.
- `./scripts/test.sh typed`:
  - `typed suite`: `46/46` (`1288/1288` legacy files identical)
  - `typed torture suite`: `6/6`
  - `typed benchmark overlay`: `3/3` (`struct_dot` `5.27ms` typed vs `8.17ms` dynamic, `1.55x`)
