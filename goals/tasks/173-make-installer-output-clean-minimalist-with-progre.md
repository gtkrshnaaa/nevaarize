---
id: "173"
title: "Make installer output clean minimalist with progress bar"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Make installer output clean minimalist with progress bar

## Description
Refactor `scripts/install.sh` so the curl-piped installer displays a clean, minimal header and a compact progress bar, hides verbose compiler/make output on success, reports build failure diagnostics concisely, and keeps final install and PATH messages minimal. Update installer tests and documentation evidence for the new output contract.

## Acceptance Criteria
- [x] Compiler and make output are captured and hidden on success; build failures show a bounded diagnostic tail before exiting non-zero
- [x] Installer renders a clean minimal header, stage progress bar with percentage, and concise final summary with version, binary path, and PATH guidance when needed
- [x] TTY output uses an in-place animated progress bar with real object-count progress during release build; non-TTY output remains deterministic without carriage-return artifacts
- [x] Installer tests assert clean output, progress bar markers, absence of compiler/make spam, preserved failure diagnostics, and existing install/smoke checks
- [x] Installation guide and verification counts reflect the updated installer output contract
- [x] Installer and docs suites plus full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `./scripts/test.sh installer`: `31/31` checks passed, including clean non-TTY deterministic progress lines, staged progress bar markers, hidden compiler/make output on success, bounded 20-line build failure log with clear error, no binary installed after failed build, real archive extraction and release build, atomic install, cleanup, PATH guidance, version, embedded docs, and JIT smoke execution.
- Interactive pseudo-TTY sandbox check passed: `tty_rc=0`, carriage-return in-place progress updates present (445 progress updates), no compiler/make log leakage, final install summary present, clean temporary files.
- `./scripts/test.sh docs`: `68/68` checks passed with updated embedded terminal docs and verification counts.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, validator `42/42`, orchestrator `17/17`, adequacy `100/100`, engine stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants `84` guarded bridge entrypoints / `239` raise sites / `105` handle invariants / soundness `47` states, `182` transitions, `318` invariants, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Target files: `scripts/install.sh`, `tests/installer/run_install_tests.py`, `docs/INSTALLATION.md`, `README.md`, `docs/internals/testing-and-hardening-plan.md`, `core/src/docs_platform.cpp`
- Preserve existing CLI options, environment overrides, install behavior, and error semantics
