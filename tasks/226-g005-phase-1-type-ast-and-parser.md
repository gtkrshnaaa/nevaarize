---
id: "226"
title: "G005 Phase 1 Type AST and type-position parser"
type: "feat"
status: "in_progress"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G005 Phase 1 Type AST and type-position parser

## Description
Add lowercase contextual type annotation AST structures (`TypeExpr`) and dedicated type-position parsing for bindings, function parameters, return types, struct fields, generic built-ins (`array<T>`, `map<K, V>`, `task<T>`), nested `>>` closing angle splitting, and function types `(T1, T2) -> R` without adding keywords or altering dynamic tokenization/parsing.

## Acceptance Criteria
- [ ] Create `core/include/type_annotation.hpp` with `TypeKind`, `TypeExpr`, and canonical formatting
- [ ] Add optional type metadata fields to `ASTNode` in `core/include/ast.hpp`
- [ ] Implement `parseType()` and `consumeTypeAngleClose()` in `core/src/parser.cpp`
- [ ] Support typed bindings (`x: int = 0`), typed params, return types, and struct fields
- [ ] Handle nested generics (`array<array<int>>`) via `>>` splitting without changing lexer
- [ ] Support function types `(T1, T2) -> R`
- [ ] Pass `scripts/check_dependencies.py --source-only`
- [ ] Build inside Docker sandbox and verify legacy parse equivalence across 1,288 files
