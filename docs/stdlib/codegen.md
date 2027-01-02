# Standard Library: `codegen`

Import: `import stdlib codegen as cdg`

Universal polyglot code generation and atomic MVP project scaffolding across 20 target languages: `js`, `ts`, `php`, `html`, `py`, `go`, `rust`, `c`, `cpp`, `zig`, `bash`, `java`, `lua`, `nva`, `blade`, `jsx`, `tsx`, `vue`, `svelte`, `css`.

Every emitter follows the target language's idiomatic clean-code conventions (PSR-12 and `declare(strict_types=1);` for PHP, PEP 8 spacing and type hints for Python, `gofmt` tabs for Go, `rustfmt` conventions for Rust, C++26 headers and `const auto&` loops for C++, ESM exports for JS/TS, `set -euo pipefail` for Bash, `local` scoping for Lua, typed `camelCase` with `main(): void` for Nevaarize).

## Methods

| Method | Signature | Description |
| --- | --- | --- |
| `languages` | `languages()` | Returns the 20 supported language IDs |
| `hasLanguage` | `hasLanguage(lang)` | Returns `1` if `lang` is supported, `0` otherwise |
| `presets` | `presets()` | Returns the 6 MVP preset IDs (`laravel-mvp`, `nextjs-mvp`, `go-api`, `rust-cli`, `cpp-app`, `nva-cli`) |
| `module` | `module(lang, spec)` | Emits a complete clean-code module |
| `class` | `class(lang, spec)` | Emits a class, struct, or section |
| `fn` | `fn(lang, spec)` | Emits a function, method, or arrow function |
| `ifElse` | `ifElse(lang, spec)` | Emits conditional control flow |
| `match` | `match(lang, spec)` | Emits match / switch / case dispatch |
| `loop` | `loop(lang, spec)` | Emits `foreach` or `while` loops |
| `tryCatch` | `tryCatch(lang, spec)` | Emits try / catch / finally blocks |
| `html` | `html(node)` | Emits escaped HTML5 DOM trees (void tags supported) |
| `css` | `css(spec)` | Emits clean CSS `:root` tokens, `@layer`, rules, `@media`, and `@keyframes` |
| `project` | `project(preset, spec)` | Returns a manifest map of relative path to file content |
| `tree` | `tree(rootDir, manifest, opts)` | Atomically materializes a manifest after fail-closed path validation |
| `remove` | `remove(rootDir, targets, opts)` | Safely removes specific relative paths (and empty parent dirs) inside `rootDir` |
| `ephemeral` | `ephemeral(rootDir, manifest, ttlMs, opts)` | Creates files atomically, holds for `ttlMs` (capped at 300000 ms), and auto-removes what it created |
| `sweep` | `sweep(rootDir, ledger, opts)` | Removes entries from `{path: expiresAtMs}` whose timestamp is `<= nowMs` |
| `plan` | `plan(rootDir, manifest, opts)` | Dry-run diff preview (`creates`, `updates`, `skips`, `unchanged`, unified `diffs`) |
| `rollback` | `rollback(rootDir, ledger, opts)` | Undoes files from a batch ledger (array, `tree()` result, or `{path: content}` map) |
| `inject` | `inject(path, spec, opts)` | Idempotent sub-file patch (`import`, `route`, `member`, `beforeMarker`, `afterMarker`) |
| `crud` | `crud(stack, entity, fields, opts)` | Compact full-stack CRUD builder (`laravel`, `nextjs`, `go`, `rust`, `vue`, `svelte`) |

## Tree Writer Safety

- Rejects empty paths, absolute paths (`/`, `\`), null bytes, and `..` traversal before touching disk.
- Supports `{"dryRun": true}` to inspect `dirs` and `created` without writing.
- Respects `{"overwrite": false}` (default) by recording existing files in `skipped`.
- Requires `CAP_FS_WRITE` when `dryRun` is `false`.

## Architecture Boundary

- `codegen` and `edit` execute in `JIT` and `--eval-oracle` modes (using C++26 `std::filesystem` and atomic POSIX I/O). Freestanding True AOT (`nevaarize build`) covers the other 21 core runtime modules.
- Quality contract and anti-pattern reference: [codegenStandards.md](codegenStandards.md).
