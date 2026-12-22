---
id: "195"
title: "Expand edge-case verification matrix for fast paths, GC, async, and handles"
type: "test"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Test] Expand edge-case verification matrix for fast paths, GC, async, and handles

## Description
Expand edge-case verification matrix for fast paths, GC, async, and handles

## Acceptance Criteria
- [x] Fast-path boundary torture covers struct collapse, string append, array push, packed int widening, negative loops, and alias preservation
- [x] Generational GC invariants assert promotion and full reclamation, with old-to-young torture
- [x] Nested-await and sharded-handle stability fixtures enforce markers and three-mode parity
- [x] OOM fault-injection sweep passes cleanly across release, stress-GC, ASan, and UBSan binaries
- [x] AST shift folding matches masked 64-bit logical shift semantics
- [x] Full multi-layer verification pipeline passes end to end

## Verification Evidence
- New torture fixtures: `fast_path_boundary_torture.nva`, `generational_gc_torture.nva`, `constant_fold_parity.nva`; golden/negative/torture pass 27/27 across release, stress-GC, ASan, and UBSan.
- Stability fixtures `07-nested-await-progress.nva` and `08-sharded-handles.nva` pass three-mode parity; stability passes 134/134 clustered checks.
- GC invariant harness passes 45/45 in normal and `NEVAARIZE_GC_VERIFY=1` modes; codegen invariants pass 13/13.
- Allocation fault-injection sweep passes 291 checks across 9 fixtures, 142 clean OOM failures; direct failure-injection passes 10/10 release/stress and 4/4 ASan.
- Full `./scripts/test.sh verify` passed: dependency guard 23/23, docs 68/68, hygiene 3/3, installer 31/31, backlog 5/5 (245/245), validator 43/43, orchestrator 17/17, sandbox 8/8, stdlib 10/10, JSON property 2/2, performance 4/4, packaging 9/9, LSP 11/11, product 33/33, adequacy 100/100, adversarial matrix 16/16, resolver 8/8, differential 10000 cases, failure injection 10/10 + ASan 4/4, examples 1266/1266 across sanitizers/stress, TSan 6/6, fuzz, Valgrind, and soundness/handle audits.
- Fixed discovered leaks/hangs: JIT destructor drains async workers before executable memory teardown; worker execution sets `in_jit_execution`; safe value-conversion helpers avoid OOM longjmp with C++ locals; `jit_string_concat_dynamic` formats without heap-owning temporaries; GC escalates budget-pressure safepoints to full collection; AST shift folding masks counts and uses logical right shift.

## Context / Notes
- Target files: tests/torture/fast_path_boundary_torture.nva, tests/torture/generational_gc_torture.nva, tests/torture/constant_fold_parity.nva, tests/stability/fixtures/valid/07-nested-await-progress.nva, tests/stability/fixtures/valid/08-sharded-handles.nva, tests/stability/run_stability.py, tests/invariants/gc_invariants.cpp, core/include/gc.hpp, core/include/threadPool.hpp, core/src/jit/jit_runtime.cpp, core/src/jit/jit_stdlib_bridge.cpp, core/src/jit/jit_compiler.cpp, core/src/astOptimizer.cpp
- Dependencies: None
