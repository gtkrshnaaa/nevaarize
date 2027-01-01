---
id: "239"
title: "Release Nevaarize v0.4.0"
type: "release"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Release] Release Nevaarize v0.4.0

## Description
Bump Nevaarize engine version strings and live documentation headers from `0.3.0` to `0.4.0`, rebuild and verify the full runtime/typed/G006/invariant/performance/goals suite, push to `devv` and `main`, create annotated tag `v0.4.0` from `main`, and publish GitHub release `v0.4.0`.

## Acceptance Criteria
- [x] Bump version in `core/src/main.cpp`, `core/src/repl.cpp`, `core/src/lsp.cpp`, and `docs/`
- [x] Rebuild `bin/nevaarize` inside Docker and verify `--version` prints `Nevaarize v0.4.0`
- [x] Pass full verification suite (typed, G006, torture, overlay, invariants, performance, goals, hygiene)
- [ ] Package release tarball (`scripts/package.sh --version v0.4.0`) - skipped: requires private `NEVAARIZE_RELEASE_SEED_HEX`
- [x] Commit on `devv`, push `devv` and `main`, tag `v0.4.0` on `main`, and publish GitHub release `v0.4.0`
- [ ] Clean up temporary Docker artifacts
