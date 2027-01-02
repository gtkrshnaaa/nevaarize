# Task 327 - Upgrade `stdlib codegen` to Full Structural Manipulation Suite

- **ID**: `327`
- **Status**: `in_progress`
- **Goal**: `G019` (no new goal created; continuing directly under G019)
- **Branch**: `devv`

## Objective

Address every weakness surfaced in the self-audit of `stdlib codegen` and elevate it from a file-level generator into a deterministic, token-efficient, fail-closed **structural manipulation engine** for AI agents across 20 languages.

## Deep Audit Gaps Covered

1. **Token overhead on single-language custom IR (~125%)** -> compact shorthand DSL (`"name:string,price:int,active:bool"`) and full-stack domain builder `cdg.crud(...)` (targeting 40x-80x expansion).
2. **No sub-file mutation** -> bridge `codegen` + `edit` via `cdg.inject(...)` (idempotent `import`, `route`, `member`, `beforeMarker`, `afterMarker` with CRLF/LF retention and atomic write).
3. **No preview/undo safety net for large batches** -> `cdg.plan(...)` (create/update/skip/unchanged + unified diff without touching disk) and `cdg.rollback(...)` (undo a batch cleanly from a ledger map/file).
4. **Symlink escape gap** -> verify canonical resolved parent directories stay inside canonical `rootDir` in `tree`, `remove`, `ephemeral`, `sweep`, and `plan`.
5. **Idiomatic IR gaps** -> native Go `if err != nil`, Rust `Result`/`?`, Zig `try`/`errdefer`, C-style `for (init; cond; step)`, `generics`, `extends`/`implements`, `annotations`/`#[derive(...)]`, and field visibility (`private`/`protected`/`readonly`).
6. **Thin MVP presets** -> `cdg.crud(stack, entity, fields [, opts])` producing complete connected BE + FE + validation + route + view + test slices for `laravel`, `nextjs`, `go`, `rust`, `vue`, and `svelte`.

## Execution Phases

### Phase 1 - Safety, Diff Preview & Undo Ledger
- [ ] Add canonical path/symlink boundary check helper shared across `codegen_presets.cpp` and `codegen_lifecycle.cpp`.
- [ ] Implement `cdg.plan(rootDir, manifest [, opts])` returning `{ok, creates, updates, skips, unchanged, diffs, error}` using existing diff logic.
- [ ] Implement `cdg.rollback(rootDir, ledger [, opts])` to safely undo files created by a batch (with `dryRun` and `force` flags).
- [ ] Wire into JIT, `--eval-oracle`, `grammar_registry.cpp`, and `docs/stdlib/codegen.md`.

### Phase 2 - Sub-File Structural Mutation (`cdg.inject`)
- [ ] Add `core/stdlib/src/codegen_inject.cpp` reusing `edit` atomic write + CRLF/LF + unified diff helpers.
- [ ] Support idempotent modes: `import`, `route`, `member` (insert inside class/struct/impl before closing brace), `afterMarker`, `beforeMarker`.
- [ ] Require `CAP_FS_WRITE` unless `dryRun: true`; never duplicate existing lines/imports/routes.

### Phase 3 - High-Leverage Domain Builder (`cdg.crud`) & Compact Shorthand
- [ ] Add `core/stdlib/src/codegen_crud.cpp` with compact field parser (`"name:string,price:int,active:bool"` -> typed IR).
- [ ] Implement `cdg.crud(stack, entity, fields [, opts])` for:
  - `laravel`: Model, Migration, FormRequest, Service, Controller, API Route, Blade index/form views, CSS tokens, Feature Test.
  - `nextjs`: Types, API route (`GET`/`POST`), List page TSX, Form component TSX, CSS sheet, smoke test.
  - `go`: Model, Repository, HTTP Handler, unit test.
  - `rust`: Struct + `impl` + error enum + unit tests.
  - `vue`: SFC CRUD view + scoped CSS + types.
  - `svelte`: Svelte 5 runes CRUD view + CSS + types.

### Phase 4 - Idiomatic IR Closure
- [ ] Lower `tryCatch` idiomatically for Go (`if err != nil`), Rust (`match`/`?`), and Zig (`catch |err|`).
- [ ] Add `generics`, `extends`, `implements`, `annotations` (`#[derive(...)]`, `@dataclass`, `#[Route]`), and field visibility (`private`, `protected`, `readonly`).
- [ ] Add `mode: "cfor"` (`init`, `cond`, `step`) to `loop`.

### Phase 5 - Verification Matrix & Publication
- [ ] Expand `tests/stdlib/runCodegenTests.nva` to `45+` distinct, non-redundant tests covering Phases 1-4 (incl. symlink escape rejection, idempotent double-inject, `plan` diff accuracy, `rollback` restore, `crud` compression ratio measurement, and idiomatic IR).
- [ ] Pass `make CXX=clang++-19 -j$(nproc) release` with `ZERO_WARNINGS` and dependency allowlist PASS.
- [ ] Pass `-grammar`, `JIT`, and `--eval-oracle` exact parity.
- [ ] Pass real compiler/checker validation on host (`clang++-19 -std=c++26 -Werror`, `gcc -std=c11 -Werror`, `python3 -m py_compile`, `bash -n`, `nevaarize -grammar`).
- [ ] Update `docs/stdlib/codegen.md` and `nevaarize docs module codegen --json`, mark task `327` `done`, and push to `origin/devv` and `origin/main`.

## Acceptance Criteria

- Zero external dependencies, pure C++26, `ZERO_WARNINGS`, no custom `-Wl,` flags.
- Clean `camelCase.nva` test naming (no underscores, no leading digits).
- `cdg.crud("laravel", "Product", "name:string,price:int,active:bool")` achieves significant byte compression (`<= 5%` input/output ratio).
- Every `codegen` write/delete/inject operation fails closed on traversal, absolute paths, and symlink escapes.
