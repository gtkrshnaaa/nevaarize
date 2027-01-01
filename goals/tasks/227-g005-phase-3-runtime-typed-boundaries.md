---
id: "227"
title: "G005 Phase 3 runtime typed boundary checks across JIT and evaluator"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G005 Phase 3 runtime typed boundary checks across JIT and evaluator

## Description
Add checked runtime boundary validation (`jit_check_typed_boundary` and matching evaluator check) for typed bindings receiving dynamic or `any` values so mismatched runtime types fail closed cleanly with parity across optimized JIT, no-opt JIT, and the reference evaluator while proven-static bindings emit zero extra instructions.

## Acceptance Criteria
- [x] Declare and implement `jit_check_typed_boundary` in `core/include/jit_internal.hpp` and `core/src/jit/jit_runtime_part01.inc`
- [x] Emit ABI-aligned boundary call in `core/src/jit/jit_stmt_part01.inc` via `emitNativeCall` only when binding is non-`any` typed and not statically proven
- [x] Mirror check in `core/src/evaluator_part03.inc` for `--verify-jit` parity (respecting eager async evaluation in `eval-oracle`)
- [x] Add valid and failing `any -> int` runtime boundary tests to `tests/typed/run_typed_tests.py`
- [x] Rebuild and pass `./scripts/test.sh typed` and `./scripts/test.sh invariants`

## Verification Evidence
- `./scripts/test.sh build`: clean release build; linkage allowlist verified.
- `./scripts/test.sh typed`: `46/46` passed (`1288/1288` legacy files identical, `12/12` typed examples, `10/10` positive, `20/20` negative, `2/2` runtime boundaries, `1/1` LSP).
- `./scripts/test.sh invariants`: GC `46/46`, GC verify `46/46`, codegen `13/13`, source size audit green, `89` GC bridges, `345` longjmp sites, `105` handles, soundness model `47/182/318`.
