---
id: "156"
title: "Upgrade Nevaarize to C++26 toolchain, flags and policy"
type: "refactor"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Refactor] Upgrade Nevaarize to C++26 toolchain, flags and policy

## Description
Upgrade Nevaarize to C++26 toolchain, flags and policy

## Acceptance Criteria
- [x] Default build compiler switched to clang++ with all targets using `-std=c++26`
- [x] Makefile requires C++26 mode, rejects older `-std=` flags, and preserves baseline x86-64-v2 hardening flags
- [x] Dependency policy allowlist updated for C++26 headers and enforced standard-flag validation
- [x] GC register capture works under Clang debug and sanitizer builds without clobbering GPRs before spill
- [x] Clang sanitizer runtime package added to the Docker sandbox image; Clang-only UBSan function check disabled conditionally
- [x] Toolchain docs, README, HTML pages, benchmark scripts, and source comments updated to C++26
- [x] Full Docker verification pipeline green with Clang 18 C++26

## Context / Notes
- Target files: Makefile, Dockerfile, core/include/gc.hpp, core/src/jit/jit_runtime.cpp, scripts/dependency_policy/, tests/policy/, docs/, README.md, languagebench/
- Dependencies: None. Latest ISO-published standard is still C++23 until the C++26 second DIS ballot and publication complete; there is no C++25. The project now targets C++26 draft mode via `-std=c++26`.

## Verification Evidence
- `./scripts/test.sh clean-build`: clean release build completed with clang++ 18 `-std=c++26`.
- `./scripts/test.sh verify`: full pipeline passed; adequacy 100/100, differential 10000/10000, Valgrind 0 errors, examples 1265/1265.
- `./scripts/test.sh deps-check`: strict source policy, 23 guard tests, and binary linkage allowlist passed.
- `./scripts/test.sh build-tsan` and `./scripts/test.sh tsan tests/golden/07_async_concurrency.nva`: Clang C++26 TSan build/run passed.
- UBSan Clang build passes all 14 golden/torture tests after conditionally disabling Clang-only function-pointer type check instrumentation for JIT entry (`-fno-sanitize=function`).
- `make -n release CXX=g++` inside Docker fails early with clear C++26 toolchain requirement message.
