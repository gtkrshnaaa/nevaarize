---
id: "224"
title: "Bump Nevaarize engine version to v0.3.0 and publish release"
type: "release"
status: "in-progress"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Release] Bump Nevaarize engine version to v0.3.0 and publish release

## Description
Bump the Nevaarize engine version string and user-facing documentation from v0.2.3 to v0.3.0, rebuild the static release binary inside Docker, verify packaging and docs suites, push `devv` and `main`, tag `v0.3.0` from `main`, and publish the signed release artifacts on GitHub.

## Acceptance Criteria
- [x] Update engine version to v0.3.0 in CLI, REPL, LSP, docs, installation guide, and packaging test fallback
- [x] Rebuild release binary inside Docker and confirm `./bin/nevaarize --version` reports `Nevaarize v0.3.0`
- [x] Pass Docker packaging verification suite 15/15
- [x] Pass Docker docs and language hygiene suites 68/68 and 3/3
- [ ] Push version bump commit to `devv` and `main`
- [ ] Tag `v0.3.0` on `main` and publish signed release artifacts

## Verification Evidence
- `./scripts/test.sh build`: release build completed inside Docker.
- `./bin/nevaarize --version`: `Nevaarize v0.3.0`.
- `./scripts/test.sh packaging`: `15/15 packaging checks passed`.
- `./scripts/test.sh docs`: `68/68 docs checks passed`, `3/3 language hygiene checks passed`.

## Context / Notes
- Bump target: `v0.2.3` -> `v0.3.0`.
- Release artifacts produced by `scripts/package.sh` with Ed25519 signing and SBOM.
