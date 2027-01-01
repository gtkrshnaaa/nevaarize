---
id: "155"
title: "Enforce strict C++ stdlib only dependency policy guard"
type: "feature"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Enforce strict C++ stdlib only dependency policy guard

## Description
Enforce strict C++ stdlib only dependency policy guard

## Acceptance Criteria
- [x] Executable source/manifest/build-flag audit allowlists only C++23 stdlib, compiler intrinsics, and explicit POSIX/Linux OS headers
- [x] Rejects third-party includes, computed/absolute/traversal includes, dynamic loading APIs, vendored dirs, manifests, prebuilt archives, external flags, and system header shadowing
- [x] Makefile parse-time guard, command-line override rejection, and post-link binary linkage audit prevent bypassing make
- [x] Behavioral self-tests cover guard violations and allowed fixtures with zero mock theater
- [x] Test runner, adequacy gate, README, and internal policy documentation updated
- [x] Full Docker verification pipeline green

## Context / Notes
- Target files: scripts/check_dependencies.py, scripts/dependency_policy/, tests/policy/, Makefile, scripts/test.sh, tests/adequacy/run_adequacy.py, docs/internals/dependency-policy.md, README.md
- Dependencies: None

## Verification Evidence
- `./scripts/test.sh deps-check`: source policy, 22 behavioral guard tests, release build, and binary linkage allowlist passed.
- `./scripts/test.sh adequacy`: 100/100 (regression/portability 8/8 including dependency source policy, guard tests, and binary allowlist).
- `./scripts/test.sh verify`: full pipeline passed; adequacy 100/100, differential 10000/10000, Valgrind 0 errors, fuzz 0 crashes, examples 1265/1265.
- `make -n release CXXFLAGS=-march=native`, `CXXFLAGS=-lcurl`, `INCLUDES=-I/usr/include`, injected `CXX`, and temporary `package.json` all fail before compilation.
