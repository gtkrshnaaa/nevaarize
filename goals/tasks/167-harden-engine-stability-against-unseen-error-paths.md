---
id: "167"
title: "Harden engine stability against unseen error paths"
type: "fix"
status: "done"
created_at: "2026-12-17"
updated_at: "2026-12-17"
---

# [Fix] Harden engine stability against unseen error paths

## Description
Execute the six-point engine stability hardening plan against unseen error paths while preserving maximum performance, low RAM/CPU usage, Linux x86-64 target, zero external dependencies, and the existing syntax design.

## Acceptance Criteria
- [x] Audit every JIT bridge error path for longjmp-safe cleanup, add automated audit plus ASan/LSan caught-error coverage, and fix all discovered leaks
- [x] Add systematic deterministic allocation and mmap fault injection in debug/sanitizer builds with a sweep runner that proves clean catchable/defined failures and no leaks or engine faults
- [x] Expand generative fuzzing and differential generation beyond the current subset toward full grammar/stdlib coverage with mode parity checks
- [x] Expand sanitizer and concurrency coverage, including TSan HTTP/resolver/async paths and bounded memory/soak checks
- [x] Make runtime helpers fail closed with invariant checks and add mechanical/behavioral coverage for malformed handles and invalid states
- [x] Add a semi-formal soundness/stability model document and executable checker for critical core invariants, and run full verification gates green
- [x] Preserve benchmark performance/RSS and strict IEEE-754 defaults, commit work atomically, and push `devv` plus `main` after completed work

## Context / Notes
- Target files: `core/src/jit/`, `core/include/`, `tests/stability/`, `tests/adversarial/`, `tests/fuzz/`, `tests/differential/`, `tests/invariants/`, `scripts/test.sh`, `docs/internals/`
- Release hot path must not gain runtime overhead from debug-only fault injection or audit hooks
- Push both `devv` and `main` at completed work milestones per explicit user instruction
- Final evidence: `doc-verify` stability `118/118`, adequacy `100/100`, backend `26/26`, differential `10000/10000`, fault injection `10/10` plus ASan `4/4`, TSan `6/6`, grammar matrix `24/24`, invariants `84` guarded bridges / `239` raise sites / `105` handle checks / soundness model `318` invariants, examples `1266/1266` across release/stress-GC/ASan/UBSan, Valgrind and fuzz gates green.
