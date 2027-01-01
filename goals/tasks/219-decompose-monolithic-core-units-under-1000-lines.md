---
id: "219"
title: "Decompose monolithic core units under 1000 lines"
type: "refactor"
status: "done"
created_at: "2026-12-25"
updated_at: "2026-12-25"
---

# [Refactor] Decompose monolithic core units under 1000 lines

## Description
Split the seven audited monolithic core units into bounded include-part units under 1000 lines each while preserving behavior and verification gates.

## Acceptance Criteria
- [x] Decompose `jit_expr.cpp`, `jit_stmt.cpp`, `jit_stdlib_bridge.cpp`, `jit_compiler.cpp`, `jit_runtime.cpp`, `http.cpp`, and `evaluator.cpp`
- [x] Keep every wrapper and every part file at or below 1000 lines
- [x] Preserve all behavior and build with the strict dependency policy
- [x] Add `tests/invariants/audit_source_size.py` and wire it into `scripts/test.sh invariants` and `verify`
- [x] Pass source size audit, golden 9/9, negative 9/9, and diagnostics 18/18

## Verification Evidence
- `audit_source_size.py`: `7 core units and all decomposition parts are <= 1000 lines`.
- `./scripts/test.sh golden`: `9/9`.
- `./scripts/test.sh negative`: `9/9`.
- `./scripts/test.sh diagnostics`: `18/18`.
- Commit: `dc12413`.

## Context / Notes
- Target files: the seven core source wrappers and their `.inc` part files, `tests/invariants/audit_source_size.py`, `scripts/test.sh`, README and verification docs.
- Dependencies: tasks 212 to 218.
