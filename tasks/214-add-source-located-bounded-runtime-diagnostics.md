---
id: "214"
title: "Add source-located bounded runtime diagnostics"
type: "fix"
status: "done"
created_at: "2026-12-24"
updated_at: "2026-12-25"
---

# [Fix] Add source-located bounded runtime diagnostics

## Description
Add bounded source-located call stack diagnostics for JIT, cached JIT, no-opt JIT, evaluator, imported modules, async exceptions, and recursion overflow.

## Acceptance Criteria
- [x] Record compile-time source spans with file, line, column, function identity, and inline call context without adding hot-path JIT instructions
- [x] Persist diagnostic span metadata in the persistent JIT cache and register lazy image spans
- [x] Capture bounded stack frames on unhandled runtime errors and hardware traps with secret redaction
- [x] Add evaluator call frames and plain catchable messages while preserving source-located unhandled traces
- [x] Preserve worker traces across async await propagation and show both worker and await frames
- [x] Resolve evaluator relative imports from the importing file directory for parity
- [x] Add repository diagnostics fixtures and runner covering nested calls, exception propagation, async, imports, recursion overflow, and undefined variables across all three modes
- [x] Wire diagnostics suite into `scripts/test.sh` all, verify, and standalone command
- [x] Pass diagnostics 18/18, validator 43/43, golden 9/9, negative 9/9, docs 68/68, and hygiene 3/3

## Implementation Summary
- Added `DiagnosticRegistry` with interned files/functions, inline context chains, image span tables, bounded stack scanning, and frame formatting.
- Added JIT span guards on statements and expressions, inline caller chains, lazy source line offsets, and cache format v4 metadata with epoch bump.
- Added ucontext-based hardware trap register capture, recursion-overflow short-circuit, async worker trace transfer, and evaluator frame tracking.
- Added `tests/diagnostics/` suite and documented the runtime diagnostics contract and ucontext allowlist.

## Verification Evidence
- `./scripts/test.sh diagnostics` passed `18/18`.
- `./scripts/test.sh validator` passed `43/43`.
- `./scripts/test.sh docs` passed `68/68` and hygiene `3/3`.
- `./scripts/test.sh golden` passed `9/9`, `./scripts/test.sh negative` passed `9/9`.
- Commits: `1dea060`, `e7612d3`.

## Context / Notes
- Target files: `core/include/diagnostics.hpp`, `core/src/diagnostics.cpp`, `core/src/jit/jit_diagnostics.cpp`, JIT/cache/runtime/evaluator sources, diagnostics tests, runtime contract, dependency policy.
- Dependencies: tasks 212 and 213.
