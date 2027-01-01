---
id: "198"
title: "Add age-based two-cycle young generation promotion"
type: "feature"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Feature] Add age-based two-cycle young generation promotion

## Description
Add age-based two-cycle young generation promotion

## Acceptance Criteria
- [x] GCHeader adds AGE_BIT without changing 16-byte header layout and limits allocation size to AGE_BIT
- [x] Young survivors age on first minor cycle and promote to old on the second cycle
- [x] Invariants verify old objects never retain AGE_BIT and young/old list membership stays consistent
- [x] Generational fixtures and documentation updated for two-cycle promotion
- [x] Core GC tests pass

## Verification Evidence
- `tests/invariants/gc_invariants.cpp` passes 46/46 checks including aging, second minor promotion, old retention across minor, and full reclamation.
- `NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize languagebench/bench_verified.nva` passes all checksum categories with nine benchmark categories plus async.
- GC documentation in `docs/internals/jit-architecture.md` reflects two-cycle aging; old container registration now occurs only on promotion.

## Context / Notes
- Target files: core/include/gc.hpp, tests/invariants/gc_invariants.cpp, docs/internals/jit-architecture.md
- Dependencies: None
