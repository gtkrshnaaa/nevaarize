---
id: "011"
title: "Wire AST to IR optimizer and reference evaluator oracle pipeline"
type: "feat"
status: "done"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Feat] Wire AST to IR optimizer and reference evaluator oracle pipeline

## Description
Fulfill `SG-1` / Phase 3.2 of `docs/internals/testing-and-hardening-plan.md` by connecting the existing disconnected IR/Optimizer/CodeGen/Evaluator infrastructure:
1. Complete `IRGenerator` (`core/include/irGenerator.hpp` + `core/src/irGenerator.cpp`) and `IRModule`/`IROpcode` (`core/include/ir.hpp`) + `Optimizer` (`core/include/optimizer.hpp`, `core/src/optimizer.cpp`) for constant folding, DCE, strength reduction, and loop optimization.
2. Complete `CodeGenerator::generate(const IRFunction&)` (`core/src/codeGen.cpp`) and/or wire an IR lowering + `--ir-oracle` / reference AST/IR evaluator (`core/include/runtime.hpp` / `core/src/evaluator.cpp`) so Nevaarize has a built-in native reference oracle in C++23 (`--eval-oracle` / `--ir-opt`).
3. Hook the C++ reference oracle into `tests/differential/diff_runner.py` alongside the Python AST oracle and `--jit-no-opt` for multi-oracle cross-checking.

## Acceptance Criteria
- [x] AST -> `IRModule` -> `Optimizer` pipeline executes verifiable optimization passes cleanly with zero warnings
- [x] Native C++ reference evaluator / IR oracle (`--eval-oracle` or `--ir`) executes valid Nevaarize programs deterministically and matches JIT outputs
- [x] `tests/differential/diff_runner.py` validates against the C++ reference oracle and `--jit-no-opt` with zero mismatches
- [x] Existing `--jit-no-opt`, `golden`, `negative`, `torture`, and `examples` suites stay 100% green

## Context / Notes
- Target files: `core/include/ir.hpp`, `core/include/irGenerator.hpp`, `core/include/optimizer.hpp`, `core/include/runtime.hpp`, `core/src/optimizer.cpp`, `core/src/codeGen.cpp`, `core/src/main.cpp`, `Makefile`, `tests/differential/diff_runner.py`
- Dependencies: `010`
