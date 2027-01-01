---
id: "005"
title: "Fix short-circuit, NaN comparisons, div/mod traps, register spilling, loops, and finally blocks"
type: "fix"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Fix] Fix short-circuit, NaN comparisons, div/mod traps, register spilling, loops, and finally blocks

## Description
Fix short-circuit, NaN comparisons, div/mod traps, register spilling, loops, and finally blocks

## Acceptance Criteria
- [x] Short-circuit AND/OR, IEEE-754 NaN comparisons, checked int DIV/MOD, and spill threshold fixes verified
- [x] If/else branch type intersection, loop type invalidation, throw/div loop pinning guards, pure additive shadow accumulators, and finally propagation verified
- [x] 500/500 differential runs pass without mismatch (`failures=0`)

## Context / Notes
- Target files: 
- Dependencies: None
