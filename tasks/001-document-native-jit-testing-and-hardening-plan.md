---
id: "001"
title: "Document native JIT testing and hardening plan"
type: "docs"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Docs] Document native JIT testing and hardening plan

## Description
Document a comprehensive, pure-native testing, fuzzing, and JIT/GC hardening plan in `docs/internals/testing-and-hardening-plan.md` with explicit global and specific goals, audit findings, multi-layer verification strategy, and phased execution gates.

## Acceptance Criteria
- [x] Global goal and measurable specific goals are explicitly defined
- [x] Empirical baseline and directly observed JIT/GC/parser gaps are documented accurately
- [x] Multi-layer testing architecture (differential oracle, fuzzing, STRESS_GC, combinatorial matrix, golden/negative assertions) is fully specified
- [x] Phased native hardening roadmap and Docker sandbox acceptance gates are documented
- [x] Linked from `docs/internals/README.md` with 100% English content and zero em dashes or emojis

## Context / Notes
- Target files: `docs/internals/testing-and-hardening-plan.md`, `docs/internals/README.md`
- Dependencies: None
