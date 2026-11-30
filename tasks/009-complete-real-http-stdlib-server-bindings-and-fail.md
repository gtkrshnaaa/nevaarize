---
id: "009"
title: "Complete real HTTP stdlib server bindings and fail-loud audit"
type: "feat"
status: "todo"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Feat] Complete real HTTP stdlib server bindings and fail-loud audit

## Description
Eliminate the remaining mocked/stubbed stdlib bridges in `core/src/jit.cpp` (`SG-4`, Phase 2.2 of `docs/internals/testing-and-hardening-plan.md`):
1. Wire `http.route`, `http.serve`, `http.Server`, `http.Route`, `http.Listen` in `core/src/jit.cpp` to the real `nevaarize::stdlib::HTTPServer` implementation in `core/stdlib/src/http.cpp` / `core/stdlib/include/http.hpp` (supporting route handler registration and callback invocation into compiled Nevaarize functions or structured JSON responses), plus add clean server lifecycle management (`stop` / non-blocking handle or test mode).
2. Audit every `compileStatement`, `compileExpr`, and stdlib dispatch branch in `core/src/jit.cpp` for any remaining silent fallbacks, no-ops, or unhandled node types and replace them with explicit fail-loud errors.
3. Add golden/negative test coverage for HTTP parsing/stringify/server bindings and fail-loud stdlib error cases.

## Acceptance Criteria
- [ ] `jit_http_route` and `jit_http_serve` bind to real `HTTPServer` (`core/stdlib/src/http.cpp`) rather than mock/no-op stubs
- [ ] All `http` methods declared in `core/src/grammar.cpp` (`Server`, `Route`, `Listen`, `Get`, `Post`, plus `route`, `serve`, `parse`, `stringify`) are consistently handled or fail loudly with explicit errors
- [ ] Audit of `core/src/jit.cpp` confirms zero silent no-op stubs or unhandled AST/type fallthroughs
- [ ] Automated tests in `tests/` verify HTTP bindings and fail-loud stdlib diagnostics under Docker sandbox

## Context / Notes
- Target files: `core/src/jit.cpp`, `core/stdlib/include/http.hpp`, `core/stdlib/src/http.cpp`, `core/src/grammar.cpp`, `tests/golden/`, `tests/negative/`
- Dependencies: `008`
