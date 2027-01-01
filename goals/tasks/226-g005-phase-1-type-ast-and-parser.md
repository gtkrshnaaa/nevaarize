---
id: "226"
title: "G005 Phase 1 Type AST and type-position parser"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G005 Phase 1 Type AST and type-position parser

## Description
Add lowercase contextual type annotation AST structures (`TypeExpr`) and dedicated type-position parsing for bindings, function parameters, return types, struct fields, generic built-ins (`array<T>`, `map<K, V>`, `task<T>`), nested `>>` closing angle splitting, and function types `(T1, T2) -> R` without adding keywords or altering dynamic tokenization/parsing.

## Acceptance Criteria
- [x] Create `core/include/type_annotation.hpp` with `TypeKind`, `TypeExpr`, and canonical formatting
- [x] Add optional type metadata fields to `ASTNode` in `core/include/ast.hpp`
- [x] Implement `parseType()` and `consumeTypeAngleClose()` in `core/src/parser.cpp`
- [x] Support typed bindings (`x: int = 0`), typed params, return types, and struct fields
- [x] Handle nested generics (`array<array<int>>`) via `>>` splitting without changing lexer
- [x] Support function types `(T1, T2) -> R`
- [x] Pass `scripts/check_dependencies.py --source-only`
- [x] Build inside Docker sandbox and verify legacy parse equivalence across 1,288 files

## Verification Evidence
- `./scripts/test.sh build`: clean release build with zero errors/warnings on G005 files; linkage allowlist verified.
- `./scripts/test.sh typed`: `44/44` passed (`1288/1288` legacy files identical, `12/12` typed examples, `10/10` positive, `20/20` negative, `1/1` LSP).
- `./scripts/test.sh goals`, `validator` (`43/43`), `lsp` (`11/11` + `14/14` + `13/13`), `hygiene` (`3/3`), `invariants`, `performance` (`4/4`, startup RSS `1152 KB`).
