---
id: "168"
title: "Harden Nevaarize syntax validator"
type: "fix"
status: "in-progress"
created_at: "2026-12-17"
updated_at: "2026-12-17"
---

# [Fix] Harden Nevaarize syntax validator

## Description
Strengthen the Nevaarize syntax validation foundation across the lexer, parser, and `-grammar` static validator without changing the language syntax design. Close invalid-code gaps, remove false positives on valid code, make imports and stdlib method metadata accurate, and add a deterministic validator regression gate.

## Acceptance Criteria
- [ ] Lexer rejects malformed strings (invalid escapes, newline after escape, trailing escape at EOF), malformed numeric literals, and unsafe non-printable diagnostics, while emitting one clean No-Underscore error per identifier
- [ ] Parser enforces statement terminators after return/throw, rejects return outside functions, validates struct field separators, and detects duplicate function parameters/struct fields
- [ ] GrammarChecker covers all built-in globals, all known stdlib modules/methods (including async/system/net/sync), validates stdlib and imported-file calls, resolves local imports relative to the source file, and eliminates false errors on valid repository code
- [ ] Validator regression suite covers valid fixtures plus invalid syntax/semantic cases with expected diagnostics and exits, and is wired into `scripts/test.sh`
- [ ] Docs updated and targeted stability/full verification evidence recorded
- [ ] Work committed atomically and pushed to `devv` and `main`

## Context / Notes
- Target files: `core/src/lexer.cpp`, `core/include/lexer.hpp`, `core/src/parser.cpp`, `core/include/parser.hpp`, `core/include/grammar.hpp`, `core/src/grammar.cpp`, `core/src/main.cpp`, `tests/validator/`, `tests/negative/`, `scripts/test.sh`, `docs/spec/grammar-syntax.md`, `docs/internals/testing-and-hardening-plan.md`
- Preserve existing syntax design and runtime behavior for valid programs.
- Zero external dependencies, C++26 stdlib only, Linux x86-64 contract.
