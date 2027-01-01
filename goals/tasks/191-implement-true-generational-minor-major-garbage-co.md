---
id: "191"
title: "Implement true generational minor/major garbage collection"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Implement true generational minor/major garbage collection

## Description
Implement true generational minor/major garbage collection

## Acceptance Criteria
- [x] GCHeader carries generation bit without changing 16-byte header layout
- [x] Minor collection traces roots plus old containers, sweeps young list only, and promotes young survivors
- [x] Major collection traces both generations, rebuilds old container list, and runs periodically or under budget pressure
- [x] Young/old bookkeeping verified by invariants, GC verify mode, and old-to-young torture fixture
- [x] GC internals documentation reflects the generational design

## Verification Evidence
- `core/include/gc.hpp` adds young/old lists, `YOUNG_BIT`, young byte/object thresholds, minor/major sweep paths, and invariant checks for generation membership and counters.
- Old containers (arrays, maps, structs, unknown payloads) register on promotion and are scanned during minor collection; full collection every 8 minors or on budget pressure rebuilds the list.
- `tests/torture/generational_gc_torture.nva` verifies old map/array/struct references to new young values survive repeated minor and full collections; torture suite passed 7/7 with `NEVAARIZE_GC_VERIFY=1`.
- Golden/negative/torture 24/24 passed under GC verify; `examples/gcStress.nva` and verified benchmark passed under GC verify.

## Context / Notes
- Target files: core/include/gc.hpp, docs/internals/jit-architecture.md, tests/torture/generational_gc_torture.nva
- Dependencies: None
