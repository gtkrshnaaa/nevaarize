---
id: "245"
title: "G008 Phase 1: Virtual memory and typed raw region access in baremetal stdlib"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G008 Phase 1: Virtual memory and typed raw region access in baremetal stdlib

## Description
Create `core/stdlib/include/baremetal.hpp` and `core/stdlib/src/baremetal.cpp` with handle-based `mmap`, `munmap`, `mprotect` (W^X enforced), `madvise`, `memfdCreate`, `regionSize`, and bounds/alignment-checked typed accessors (`readByte`/`writeByte`, `readI32`/`writeI32`, `readU32`/`writeU32`, `readU64`/`writeU64`, `readF32`/`writeF32`) with RAII cleanup and capability gating.

## Acceptance Criteria
- [x] Implement `BaremetalRuntime` virtual memory & typed raw region accessors in `core/stdlib/include/baremetal.hpp` and `core/stdlib/src/baremetal.cpp`
- [x] Enforce W^X (`PROT_WRITE | PROT_EXEC` rejected), bounds, alignment, and capability checks
- [x] Wire `baremetal` into `grammar_registry.cpp`, `jit_internal.hpp`, `jit_baremetal_bridge.cpp`, `jit_expr_part07.inc`, and `evaluator_part02.inc`
- [x] Build and verify Phase 1 + invariants inside Docker
