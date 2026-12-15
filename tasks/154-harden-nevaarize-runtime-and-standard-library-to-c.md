---
id: "154"
title: "Harden Nevaarize runtime and standard library to computational adequacy 100/100"
type: "feature"
status: "in-progress"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Harden Nevaarize runtime and standard library to computational adequacy 100/100

## Description
Harden Nevaarize runtime and standard library to computational adequacy 100/100

## Acceptance Criteria
- [ ] Real int/float/str conversions with deterministic errors and roundtrip parity
- [ ] Sound GC: 64-bit sizes, full stack/register roots, tracked allocations, OOM error path, cycle-safe async clone and reclaimable shared memory
- [ ] Type-aware map key semantics and embedded-NUL-safe FFI/string surfaces
- [ ] Complete reference evaluator oracle for AST/operators/stdlib differential coverage
- [ ] Central capability enforcement across every filesystem/network/env/worker/evaluator path with child inheritance
- [ ] No library exit paths; structured diagnostics/traps and deterministic error boundaries
- [ ] Resource policy replaces hard-coded caps with observable configurable/cgroup-aware budgets
- [ ] System stdlib surface: binary streaming file I/O, filesystem ops, argv/env/cwd/exit, TCP/UDP/Unix sockets, streaming subprocess/worker, synchronization/cancellation primitives
- [ ] Numeric/string completeness: safe parse/format, seeded PRNG, UTF-8/bytes, integer overflow contract, NaN/Inf/signed-zero
- [ ] Harden HTTP/CSV/claw/AI/tensor/string/math modules and share semantics between JIT and evaluator
- [ ] Baseline x86-64 portability with runtime SIMD dispatch; TSan target and stack protector
- [ ] Adequacy suite: universality witnesses, full differential oracle, resource completeness, memory/concurrency/sanitizer/fuzz gates, system-surface conformance
- [ ] All tests green inside Docker sandbox with zero mock theater
- [ ] Documentation updated and changes committed/pushed to devv and main

## Context / Notes
- Constraint: zero external C++ dependencies; C++23 standard library and Linux/POSIX OS interfaces only.
- Constraint: optimize for speed and low RAM; no hidden memory growth or unbounded caches.
- Audit source: task-154 audit in session before implementation.
- Target files: core/include, core/src, core/src/jit, core/stdlib, tests, scripts, docs.
