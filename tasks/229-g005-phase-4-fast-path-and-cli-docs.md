---
id: "229"
title: "G005 Phase 4 typed fast-path propagation and CLI docs"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G005 Phase 4 typed fast-path propagation and CLI docs

## Description
Propagate statically proven and runtime-boundary-checked G005 type annotations into the JIT's existing unboxed tracking sets (`knownIntVars`, `knownArrayVars`, and `knownIntArrayVars` for proven array literals) and document optional static typed mode in `nevaarize docs types`.

## Acceptance Criteria
- [x] Propagate `int` and `array` typed bindings into `knownIntVars`, `knownArrayVars`, and literal `knownIntArrayVars` in `core/src/jit/jit_stmt_part01.inc`
- [x] Document G005 optional static typed mode in `core/src/docs_language.cpp`
- [x] Pass `./scripts/test.sh build`, `typed`, `docs`, `performance`, `invariants`, and `benchmarks-audit`
- [x] Clean up project Docker image and build cache

## Verification Evidence
- `./scripts/test.sh build`: clean release build; linkage allowlist verified.
- `./scripts/test.sh typed`: `46/46` typed + `6/6` torture + `3/3` benchmark overlay.
- `./scripts/test.sh docs`: `68/68` + `3/3` hygiene.
- `./scripts/test.sh performance`: `4/4` (startup `1152 KB`, compile `2064 KB`).
- `./scripts/test.sh invariants`: GC `46/46`, GC verify `46/46`, codegen `13/13`, `89` bridges, `345` longjmp sites, `105` handles, soundness model `47/182/318`.
- `./scripts/test.sh benchmarks-audit`: `321` categories, `26/26` self-tests.
