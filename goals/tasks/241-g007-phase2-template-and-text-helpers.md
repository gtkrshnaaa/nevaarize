---
id: "241"
title: "G007 Phase 2: Template and string formatting helpers"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G007 Phase 2: Template and string formatting helpers

## Description
Add lightweight, zero-dependency `format(pattern, argsArray)` and `template(text, valuesMap)` helpers to the `string` stdlib (JIT bridge + reference evaluator parity) for clean code/config/Markdown/HTML generation without modifying core grammar.

## Acceptance Criteria
- [x] Implement `format(pattern, argsArray)` supporting `{}` sequential placeholders, `{0}` indexed placeholders, and `{{`/`}}` escapes
- [x] Implement `template(text, valuesMap)` supporting `{{key}}` substitution with optional inner whitespace
- [x] Wire into `string.cpp`, `jit_internal.hpp`, `jit_stdlib_bridge_part01.inc`, and `jit_expr_part06.inc`
- [x] Verify JIT and `--eval-oracle` parity inside Docker
