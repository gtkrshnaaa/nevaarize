---
id: "193"
title: "Compact frontend allocations, share emitter helpers, and fold AST constants"
type: "refactor"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Refactor] Compact frontend allocations, share emitter helpers, and fold AST constants

## Description
Compact frontend allocations, share emitter helpers, and fold AST constants

## Acceptance Criteria
- [x] Lexer keyword recognition is O(1) dispatch without per-identifier linear table scans
- [x] Parser reserves AST storage from token count and main releases tokens/source before JIT compilation
- [x] Safe AST constant folding runs on optimized JIT path with evaluator/no-opt parity and correct result type tags
- [x] Repeated manual register-move emitters are consolidated into one shared helper
- [x] Performance harness gates startup and compile probe latency plus peak RSS

## Verification Evidence
- `checkKeyword` uses length-switched string views; AST reserves `tokens.size()/2+16`; `runScript` releases tokens and source before `jit.compile`.
- `AstOptimizer` folds safe int/float/bool/string constants with overflow/division guards and preserves language int result tags for comparisons, logical ops, and NOT; `constant_fold_parity.nva` passes verify-jit.
- `JIT::emitMovRegReg` replaces six duplicated lambdas in `jit_stmt.cpp` and `jit_expr.cpp`.
- Golden/negative/torture passed 26/26 under GC verify; performance suite 4/4 with startup probe 0.000s/1828KB and compile probe 0.000s/2728KB.

## Context / Notes
- Target files: core/src/lexer.cpp, core/src/parser.cpp, core/src/main.cpp, core/include/astOptimizer.hpp, core/src/astOptimizer.cpp, core/include/jit.hpp, core/src/jit/jit_compiler.cpp, core/src/jit/jit_stmt.cpp, core/src/jit/jit_expr.cpp, tests/performance/run_benchmark_tests.py
- Dependencies: None
