---
id: 250
title: Create permanent tests/regressions/ suite seeded with real fixed bugs
type: test
status: done
created_at: 2026-12-27T22:30:10+00:00
closed_at: 2026-12-27T22:35:10+00:00
---

# Task 250: Permanent Regression Suite

- [x] Create `tests/regressions/README.md` defining the permanent 1-bug = 1-regression-test rule.
- [x] Create `tests/regressions/run_regressions.py` enforcing exact `.expected` match and 3-way parity (`JIT` == `--jit-no-opt` == `--eval-oracle`).
- [x] Seed `001` through `005` from real bugs fixed in Nevaarize history.
- [x] Verify all 5 cases pass 3-way parity inside Docker (`ubuntu:26.04`) and commit on `devv`.
