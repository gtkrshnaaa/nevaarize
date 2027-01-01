---
id: "217"
title: "Add deterministic formatter and expanded LSP features"
type: "feature"
status: "done"
created_at: "2026-12-25"
updated_at: "2026-12-25"
---

# [Feature] Add deterministic formatter and expanded LSP features

## Description
Add the deterministic `nevaarize fmt` command and expand the language server with navigation, symbols, signature help, semantic tokens, code actions, and incremental synchronization.

## Acceptance Criteria
- [x] Add `nevaarize fmt [--check] <files...>` with deterministic canonical output and fail-closed invalid syntax handling
- [x] Preserve parse equivalence by token comparison and grammar validation, and preserve string/comment contents
- [x] Add formatter tests for check mode, idempotence, parse equivalence, invalid source, and help advertising
- [x] Advertise and implement definition, references, rename, document symbols, workspace symbols, signature help, semantic tokens, and code actions
- [x] Implement incremental `textDocument/didChange` ranged edits before revalidation
- [x] Add extended LSP tests covering all new requests and incremental edits
- [x] Pass formatter 8/8, LSP core 11/11, and LSP extended 14/14

## Verification Evidence
- `./scripts/test.sh formatter` passed `8/8`.
- `./scripts/test.sh lsp` passed `11/11` core and `14/14` extended checks.
- Commit: `e3d72ff`.

## Context / Notes
- Target files: `core/include/formatter.hpp`, `core/src/formatter.cpp`, `core/src/main.cpp`, `core/src/lsp.cpp`, `core/src/lsp_features.cpp`, `core/include/lsp_protocol.hpp`, LSP and tooling tests, README/EDITORS/verification docs.
- Dependencies: tasks 212 to 216.
