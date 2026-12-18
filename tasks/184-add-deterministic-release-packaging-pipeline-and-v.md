---
id: "184"
title: "Add deterministic release packaging pipeline and verification gate"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add deterministic release packaging pipeline and verification gate

## Description
Add a deterministic local release packaging pipeline for Linux x86_64 that builds or uses the static release binary, stages the binary with README, license, installation guide, and canonical stdlib docs, generates a manifest, checksum, and reproducible archive, and verifies the extracted package end to end.

## Acceptance Criteria
- [x] `scripts/package.sh` supports `--output DIR`, `--version VERSION`, `--skip-build`, and `--help`; defaults to building release with dependency policy checks; validates versions, output paths, and required files; and fails closed with clear diagnostics
- [x] `scripts/package_release.py` creates deterministic `nevaarize-<version>-linux-x86_64.tar.gz` archives with fixed mtime, ownership, modes, sorted entries, and `gzip -n` equivalent headers, plus `.sha256` checksum and external `.manifest.json` files using atomic replacement
- [x] Archive contains `bin/nevaarize`, `README.md`, `LICENSE`, `docs/INSTALLATION.md`, `docs/stdlib/*.md`, and `manifest.json` under one package root; manifest records version, target, baseline, binary hash/size, and payload file list
- [x] `tests/packaging/run_package_tests.py` verifies syntax, help, error paths, artifact metadata, checksum, archive layout and modes, extracted binary version/smoke execution/canonical docs, deterministic rebuild parity, version override, and documentation/test wiring
- [x] `Makefile` adds a `package` target, `scripts/test.sh packaging` runs the gate and `all`/`verify` include it, and README, docs/RELEASE.md, docs/INSTALLATION.md, internals testing plan, embedded terminal docs, and item counts are updated
- [x] Targeted suites, language hygiene, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `scripts/package.sh` implements `--output`, `--version`, `--skip-build`, and `--help`, runs dependency policy checks and release builds by default, validates required files/version/output paths, and stages `bin/nevaarize`, `README.md`, `LICENSE`, `docs/INSTALLATION.md`, and all `docs/stdlib/*.md`.
- `scripts/package_release.py` writes a deterministic archive with fixed epoch mtimes, root ownership, normalized modes, sorted entries, timestamp-free gzip headers, internal `manifest.json`, external `.manifest.json`, and `.sha256` checksum using atomic temporary-file replacement.
- `tests/packaging/run_package_tests.py` passes `9/9` checks covering syntax, help contract, error failures, default build artifact creation, checksum/prefix/deterministic metadata/modes/payload manifest parity, extracted binary version/smoke/canonical docs execution, byte-identical rebuild parity, `--version` override naming, and README/Makefile/test/docs wiring.
- `Makefile` exposes `package` with `PACKAGE_OUTPUT`, `scripts/test.sh packaging` runs the gate, and `all`/`verify` include it. Manual `make package PACKAGE_OUTPUT=/tmp/nva-package-make` packaged `v0.2.3` successfully.
- Targeted checks: `./scripts/test.sh packaging` passed `9/9`; `./scripts/test.sh docs` passed docs `68/68` and language hygiene `3/3`; `run_language_hygiene.py` passed `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, packaging `9/9`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `32/32`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- Repository policy forbids GitHub Actions workflows; release packaging runs locally and through the Docker sandbox test command.
- No external dependencies are added; scripts use only standard Bash tools and Python 3 stdlib.
- Language hygiene rules apply to all new scripts and documentation: English only, zero em dashes, zero emoji-like code points.
