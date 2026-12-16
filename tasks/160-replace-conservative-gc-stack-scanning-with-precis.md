---
id: "160"
title: "Replace conservative GC stack scanning with precise JIT frame and register root maps"
type: "hardening"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Replace conservative GC stack scanning with precise JIT frame and register root maps

## Description
Replace conservative GC stack scanning with precise JIT frame and register root maps

## Acceptance Criteria
- [x] Removed `scanStackRoots`, `nvaGcSpilledRegs`, and `stackTop` state from `GarbageCollector`; no raw full-stack or native-helper stack scanning remains in the collector
- [x] JIT prologues register exact frame slot byte ranges via `jit_gc_frame_push`; epilogues and exception unwinding pop frames via `jit_gc_frame_pop_rbp` and `unwindPreciseFramesTo`
- [x] `markPreciseFrames` scans only the first word of each registered 16-byte JIT slot and applies optional safepoint register snapshots
- [x] In-image JIT safepoint trampoline preserves XMM0-XMM15 and all 15 GPRs, invokes `jit_gc_safepoint_impl`, and restores registers
- [x] `JITExecutionGuard` defers collection while native runtime helpers are active; collection happens at JIT safepoints before runtime calls, allocation-capable expressions/statements, and loop preheader reservations
- [x] JIT verifier checks resolved frame-root metadata and safepoint call patches before executable mapping
- [x] Mechanical GC invariants cover 41 checks including precise frame/register roots, exception frame unwind, runtime-helper deferral, and proof that an unregistered stack pointer is not retained
- [x] Fixed TSan dependency tracking in `Makefile` so header changes rebuild all TSan objects and async suites pass
- [x] Docs updated to describe precise frame maps, safepoint trampoline, deferred helper collection, and removal of conservative fallback

## Verification Evidence
- `./scripts/test.sh verify` exited 0 on Ubuntu 26.04.1 LTS Docker sandbox.
- GC invariants: `41/41` checks pass, including `testPreciseFrameAndRegisterRoots`, `testPreciseFrameUnwind`, and `testNoConservativeStackRetention`.
- Codegen invariants: `13/13` checks pass.
- Golden/negative/torture: `23/23` pass on release, stress-GC, ASan/LSan, and UBSan binaries.
- Adequacy: `100/100`; differential: `10000/10000` checked without mismatch.
- Full example corpus: `1265/1265` under stress-GC with `NEVAARIZE_GC_VERIFY=1`, `1265/1265` under ASan/LSan, `1265/1265` under UBSan, `1265/1265` under release runner.
- Valgrind: `ERROR SUMMARY: 0 errors from 0 contexts`.
- TSan: `tests/golden/07_async_concurrency.nva` and `tests/torture/recursion_and_async_torture.nva` pass with no reports.
- GDB breakpoint on `GarbageCollector::collectWithPreciseRoots` during `memory_gc_torture.nva` under stress-GC shows call stack `collectWithPreciseRoots <- safepoint <- jit_gc_safepoint_impl(regs, regCount=15)` proving runtime safepoint collections execute with register snapshots.

## Context / Notes
- Supersedes the compatibility fallback documented in task 159. Conservative stack scanning is no longer present in the default collector or JIT runtime.
- The frame scan uses exact registered slot ranges; it never reads native C++ stack frames, saved return addresses, or arbitrary stack words.
