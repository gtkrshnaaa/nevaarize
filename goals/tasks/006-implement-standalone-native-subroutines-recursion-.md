---
id: "006"
title: "Implement standalone native subroutines, recursion depth guard, multi-arg async, and jit-no-opt flag"
type: "feat"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Feat] Implement standalone native subroutines, recursion depth guard, multi-arg async, and jit-no-opt flag

## Description
Implement standalone native subroutines, recursion depth guard, multi-arg async, and jit-no-opt flag

## Acceptance Criteria
- [x] Standalone native x86-64 subroutine compilation with mutual recursion, global sharing, and module scoping completed
- [x] Bounded recursion depth guard (`JIT_MAX_CALL_DEPTH = 4096`) and `ExceptionFrame` depth unwind verified (`8/8` negative, `7/7` golden, `5/5` torture)
- [x] Arbitrary-arity typed `async function` ThreadPool execution, `concurrentStress.nva` parallel speedup, and `--jit-no-opt` three-way differential oracle verified (`200/200`)

## Context / Notes
- Target files: 
- Dependencies: None
