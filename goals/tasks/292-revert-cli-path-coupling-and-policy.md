---
id: 292
title: Revert CLI path coupling (28b5b4c) and add mandatory framework-agnostic core policy doc
type: docs
status: done
goal: null
created_at: 2026-12-28T12:21:26+00:00
---

# Task 292: Revert CLI Path Coupling and Document Agnostic Policy

- [x] Revert commit `28b5b4c` (`ddaa30a`) so `core/src/main.cpp` contains zero `engine/cli/` or `cli/` layout assumptions.
- [x] Add `docs/internals/framework-agnostic-core.md` documenting mandatory agnostic rules, forbidden anti-patterns (including the exact reverted snippet), and approved patterns.
- [x] Link the policy from `docs/internals/README.md` and `CONTRIBUTING.md`.
- [x] Rebuild `bin/nevaarize` in Docker, verify `nevaarize sovereign version` returns `Error: Cannot open file: sovereign`, run `tests/docs/run_docs_tests.py`, clean up Docker, commit, and push to `devv` and `main`.
