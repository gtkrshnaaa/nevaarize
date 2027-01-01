---
id: "188"
title: "Remove legacy func keyword alias and standardize on function"
type: "refactor"
status: "done"
created_at: "2026-12-21"
updated_at: "2026-12-21"
---

# [Refactor] Remove legacy func keyword alias and standardize on function

## Description
Remove legacy func keyword alias and standardize on function

## Acceptance Criteria
- [x] Lexer exposes only the function keyword and rejects legacy func declarations
- [x] LSP hover and completion list function instead of func
- [x] Engine docs, README, specs, static pages, and stdlib docs describe function only
- [x] All .nva corpus files and embedded test snippets migrate func declarations to function
- [x] Validator negative fixture rejects legacy func keyword while existing function fixtures stay green
- [x] Targeted suites and example corpus pass inside Docker sandbox
- [ ] Changes committed atomically on devv and pushed to devv and main

## Verification Evidence
- Lexer keyword table now has 24 entries with only `function` mapping to `TokenType::FUNC`; legacy `func` declarations fail validation and execution.
- LSP hover and completion entries, REPL help, grammar reference comments, embedded terminal docs, README, language specs, static pages, and stdlib docs reference `function` only.
- Migrated 1,053 Nevaarize samples and fixtures plus embedded test source snippets from `func` to `function`; 1,266/1,266 example programs pass.
- Validator suite passes 43/43 including new `37-legacy-func-keyword.nva` negative fixture.
- Docker suites passed: default `all` pipeline (golden 9/9, negative 9/9, torture 6/6, docs 68/68, hygiene 3/3, installer 31/31, validator 43/43, orchestrator 17/17, sandbox 8/8, stdlib 10/10, JSON property 2/2, performance 2/2, packaging 9/9, LSP 11/11, product 33/33, backlog 245/245), examples 1266/1266, backend 32/32, harness, stability 118/118.

## Context / Notes
- Target files: core/src/lexer.cpp, core/src/lsp_features.cpp, docs surfaces, examples, tests, services/jobApi/service.nva
- Dependencies: None
