---
id: "167"
title: "Harden engine stability against unseen error paths"
type: "fix"
status: "in-progress"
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
- [ ] Expand sanitizer and concurrency coverage, including TSan HTTP/resolver/async paths and bounded memory/soak checks
- [ ] Make runtime helpers fail closed with invariant checks and add mechanical/behavioral coverage for malformed handles and invalid states
- [ ] Add a semi-formal soundness/stability model document and executable checker for critical core invariants, and run full verification gates green
- [ ] Preserve benchmark performance/RSS and strict IEEE-754 defaults, commit work atomically, and push `devv` plus `main` after completed work

## Context / Notes
- Target files: `core/src/jit/`, `core/include/`, `tests/stability/`, `tests/adversarial/`, `tests/fuzz/`, `tests/differential/`, `tests/invariants/`, `scripts/test.sh`, `docs/internals/`
- Release hot path must not gain runtime overhead from debug-only fault injection or audit hooks
- Push both `devv` and `main` at completed work milestones per explicit user instruction
