---
id: "154"
title: "Harden Nevaarize runtime and standard library to computational adequacy 100/100"
type: "feature"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Harden Nevaarize runtime and standard library to computational adequacy 100/100

## Description
Harden Nevaarize runtime and standard library to computational adequacy 100/100

## Acceptance Criteria
- [x] Real int/float/str conversions with deterministic errors and roundtrip parity
- [x] Sound GC: 64-bit sizes, full stack/register roots, tracked allocations, OOM error path, cycle-safe async clone and reclaimable shared memory
- [x] Type-aware map key semantics and embedded-NUL-safe FFI/string surfaces
- [x] Complete reference evaluator oracle for AST/operators/stdlib differential coverage
- [x] Central capability enforcement across every filesystem/network/env/worker/evaluator path with child inheritance
- [x] No library exit paths; structured diagnostics/traps and deterministic error boundaries
- [x] Resource policy replaces hard-coded caps with observable configurable/cgroup-aware budgets
- [x] System stdlib surface: binary streaming file I/O, filesystem ops, argv/env/cwd/exit, TCP/UDP/Unix sockets, streaming subprocess/worker, synchronization/cancellation primitives
- [x] Numeric/string completeness: safe parse/format, seeded PRNG, UTF-8/bytes, integer overflow contract, NaN/Inf/signed-zero
- [x] Harden HTTP/CSV/claw/AI/tensor/string/math modules and share semantics between JIT and evaluator
- [x] Baseline x86-64 portability with runtime SIMD dispatch; TSan target and stack protector
- [x] Adequacy suite: universality witnesses, full differential oracle, resource completeness, memory/concurrency/sanitizer/fuzz gates, system-surface conformance
- [x] All tests green inside Docker sandbox with zero mock theater
- [x] Documentation updated and changes committed/pushed to devv and main

## Context / Notes
- Constraint: zero external C++ dependencies; C++23 standard library and Linux/POSIX OS interfaces only.
- Constraint: optimize for speed and low RAM; no hidden memory growth or unbounded caches.
- Audit source: task-154 audit in session before implementation.
- Target files: core/include, core/src, core/src/jit, core/stdlib, tests, scripts, docs.

## Verification Evidence
- `./scripts/test.sh adequacy`: 100/100 (semantics/oracle 30/30, resource/OOM 15/15, universality 15/15, HTTP 15/15, regression/portability 25/25).
- `./scripts/test.sh all`: 23/23 passed (golden 8, negative 9, torture 6).
- `./scripts/test.sh harness`: all 11 harness/capability/transport checks passed.
- `./scripts/test.sh asan-suite`, `ubsan-suite`, `stress-gc-suite`: 14/14 passed each.
- `./scripts/test.sh diff 100 2026`: 100/100 differential cases passed.
- `./scripts/test.sh fuzz 3`: all three fuzz targets completed with 0 crashes.
- `./scripts/test.sh build-tsan` and `tsan tests/golden/07_async_concurrency.nva`: completed with expected output.
- `./scripts/test.sh clean-build`: clean baseline x86-64-v2 release build succeeded.
- `./scripts/test.sh examples`: 1265/1265 examples passed with zero hidden assertion failures.
- `./scripts/test.sh verify`: full multi-layer pipeline passed, including 10000/10000 differential cases, Valgrind 0 errors, and 1265/1265 examples.
- `ldd bin/nevaarize`: only system runtime libraries, no external C++ dependencies.
