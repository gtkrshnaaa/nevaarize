---
id: 286
title: Bump engine version to v0.6.0, push devv and main, tag and release v0.6.0
type: chore
status: done
goal: null
created_at: 2026-12-28T10:22:28+00:00
---

# Task 286: Release v0.6.0

- [x] Bump version string from `0.5.0` to `0.6.0` in `core/src/`, `README.md`, `docs/INSTALLATION.md`, `docs/RELEASE.md`, `docs/index.html`, and `docs/pages/*.html`.
- [x] Build `nevaarize` release binary inside Docker and verify `--version`, `docs`, and `aot` diagnostics report `v0.6.0`.
- [x] Commit bump on `devv`, push `devv`, fast-forward merge to `main`, and push `main`.
- [x] Create annotated tag `v0.6.0` on `main`, push tag, and publish GitHub release `v0.6.0`.
- [x] Clean up ephemeral Docker image and build cache.
