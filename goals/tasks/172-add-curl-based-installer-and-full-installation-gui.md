---
id: "172"
title: "Add curl-based installer and full installation guide"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add curl-based installer and full installation guide

## Description
Add a raw GitHub `curl -fsSL ... | bash` installer for Nevaarize that downloads a branch/tag source archive, builds the static release binary with the strict dependency guard, verifies it, and installs it to a user-writable directory with clear PATH guidance. Put the corrected one-liner in `README.md` and create a dedicated full installation tutorial at `docs/INSTALLATION.md`, updating related documentation surfaces and terminal docs.

## Acceptance Criteria
- [x] `scripts/install.sh` works when piped from raw GitHub with `curl -fsSL`: validates Linux x86-64 prerequisites, downloads a source archive over HTTPS, builds release with dependency policy enforcement, smoke-tests, and atomically installs `nevaarize`
- [x] Installer supports documented overrides for install directory, ref, repo, archive URL, local source directory, compiler, and build jobs, plus `--help`, deterministic errors, cleanup traps, and non-invasive PATH guidance
- [x] `README.md` includes the corrected `curl -fsSL` install one-liner and links to a dedicated full installation tutorial
- [x] `docs/INSTALLATION.md` provides complete prerequisites, quick install, options, PATH setup, verification, manual install, uninstall, security notes, and troubleshooting
- [x] Related docs (`GETTINGSTARTED.md`, static installation page/index, embedded terminal docs, verification status) reflect the installer and tutorial
- [x] Deterministic installer tests in `tests/installer/run_install_tests.py` run real archive extraction, release build, install, version check, smoke execution, cleanup, error paths, and documentation checks inside the Docker sandbox; wired into `scripts/test.sh` (`installer`, `all`, `verify`, `help`)
- [x] Targeted docs and installer tests plus full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `./scripts/test.sh installer`: `27/27` checks passed, including CLI and error paths, documentation surface checks, hygiene checks, real source archive generation and extraction, fresh release build with dependency guard, atomic install into a path containing spaces, cleanup trap verification, PATH guidance, untouched HOME profile check, `--version`, embedded docs check, and JIT smoke execution.
- `./scripts/test.sh docs`: `68/68` checks passed with updated embedded terminal documentation and new installation documentation included in hygiene checks.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `27/27`, validator `42/42`, orchestrator `17/17`, adequacy `100/100`, engine stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, GC bridge audit `84` guarded entrypoints, longjmp audit `239` raise sites, runtime handle audit `105` invariants, soundness model `47` states / `182` transitions / `318` invariants, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- Target files: `scripts/install.sh`, `tests/installer/run_install_tests.py`, `scripts/test.sh`, `README.md`, `docs/INSTALLATION.md`, `docs/mddocs/GETTINGSTARTED.md`, `docs/pages/installation.html`, `docs/index.html`, `docs/internals/testing-and-hardening-plan.md`, `core/src/docs_language.cpp`, `core/src/docs_platform.cpp`
- Raw script URL: `https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh`
- Correct curl flags: `-fsSL` (not `-ffsSL`)
