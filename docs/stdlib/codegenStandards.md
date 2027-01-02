# Standard Library: `codegen` Quality Standards

Canonical contract defining what `stdlib codegen` must achieve (Good) and what is strictly forbidden (Bad) across all 20 target languages, 6 MVP presets, 6 CRUD stacks, sub-file injection, and filesystem lifecycle operations.

## 1. Idiomatic Generated Code

| Area | Good (Required) | Bad (Forbidden) |
| --- | --- | --- |
| End of file | Exactly one trailing `\n` on every non-empty module | Double or triple trailing blank lines (`\n\n`) or missing final newline |
| PHP (PSR-12) | `declare(strict_types=1);`, next-line braces for classes/methods, 12-space indent inside `casts()` array, `'float'`/`'integer'`/`'boolean'` casts omitted when empty, `step="any"` on float inputs | Missing `strict_types`, inline class/method braces, double `$$var`, silent omission of float casts, empty `casts()` method |
| Python (PEP 8) | `snake_case` fields/params/methods/locals, `self` on non-static methods, `@staticmethod` when `static: true`, 2 blank lines between top-level defs, `pass` on empty blocks | `camelCase` identifiers, missing `self`, missing type hints, empty indented blocks |
| Go (`gofmt`) | Tab indentation, aligned struct columns, pointer receivers on struct methods, exported PascalCase handler names preserving entity casing (`ListBlogPosts`), explicit write error checks (`log.Printf`) | Space indentation, unaligned structs, free functions for class methods, `_, _ = w.Write(...)`, lowercase exported names (`ListBlogposts`) |
| Rust (`rustfmt` / `rustc`) | `snake_case` fields/methods/locals, immutable `let` by default (`let mut` only when `mut: true`), `&self`/`&mut self`, `pub struct<T: Bound>` + `impl<T: Bound> Name<T>`, real struct assertions in tests | `camelCase` triggering `non_snake_case`, unconditional `let mut`, missing generic bounds on `impl`, tautological `assert!(true);` tests |
| C / C++26 | Minimal sorted auto-`#include` headers with zero duplicates, `const std::string&` params, `const` locals by default, `constexpr std::string_view` in headers | Duplicate `#include`, pass-by-value `std::string`, missing `<cstdint>`/`<string>` headers |
| JS / TS / JSX / TSX | Immutable `const` by default, ESM exports, `className`/`htmlFor`, self-closing void tags, explicit `interface <Name>Props` and `: ReactElement` in TSX | Mutable `let` when unchanged, raw `class=`/`for=` in JSX/TSX, unclosed void tags |
| HTML5 / Blade / Vue / Svelte | Escape `&`, `<`, `>`, `"`, `'` in static text and attributes; render all 14 HTML5 void tags without closing tags; render `int` attrs as `"N"` and `bool` attrs as HTML5 boolean flags; preserve `{{...}}` (Vue/Blade) and `{...}` (Svelte) interpolations | Unescaped static text, empty `""` for `int`/`bool` attributes, escaped template expressions (`{a &gt; b}`), closing tags on void elements (`</wbr>`) |
| CSS | Clean `:root` tokens (no triple-dash `---`), `@layer`, `@media`, `@keyframes`, omit empty sections | Empty `:root {}` blocks, `---name` custom properties, stray blank lines when empty |
| Bash | `#!/usr/bin/env bash`, `set -euo pipefail`, `:` noop for empty blocks | Missing strict mode, empty `if`/`while` blocks |

## 2. Sub-File Mutation (`cdg.inject`)

| Good (Required) | Bad (Forbidden) |
| --- | --- |
| Idempotent full-line matching for single-line inserts | Loose substring matching (treating `"foo"` as already present inside `"foobar"`) |
| Word-boundary matching for target declarations (incl. Go `type T struct`/`interface`, Zig `const T = struct`) | Matching `class TargetHelper` when targeting `Target`, or rejecting classes containing `;` inside single-line bodies |
| Split single-line `class Empty {}` cleanly into multi-line block | Inserting members outside/above the class declaration |
| State-aware brace scanner skipping `'...'`, `"..."`, `//`, `/* ... */`, multiline backticks, and raw strings | Naive character-only `{`/`}` counting |
| Native non-brace `member` support for Python (`.py`), Lua (`.lua`), and Bash (`.sh`) | Silently failing or corrupting indent-based files |
| Reject empty/whitespace-only code, null bytes in paths, ambiguous markers, non-regular files, and files over 16 MiB | Injecting blank lines, overwriting ambiguous matches, or reading directories/devices into memory |
| Preserve CRLF/LF line endings and write atomically | Mixing EOL styles or partial in-place writes |

## 3. Domain Builders & Presets (`cdg.crud`, `cdg.project`)

| Good (Required) | Bad (Forbidden) |
| --- | --- |
| Single canonical helpers (`codegenPluralize`, `codegenToSnakeCase`, `codegenIsValidIdent`, `codegenHtmlEscape`, `codegenSingleNewline`, `codegenIsVoidTag`) | Copy-pasted divergent helpers across `.cpp` files |
| Validate `entity` and every field identifier fail-closed | Interpolating unsanitized strings into paths or identifiers |
| Case-insensitive field deduplication and skipping explicit `id` | Duplicate columns/properties (`'name', 'name'` or double `id`) |
| Smart English pluralization (irregulars, sibilants, consonant+`y`, vowel+`y`) | Naive `+ "s"` (`Categorys`, `Statuss`, `Persons`) |
| Real UTC migration timestamps (`YYYY_MM_DD_HHMMSS`) with `opts["timestamp"]` override | Hardcoded static migration timestamp causing collisions |

## 4. Filesystem Safety & Engine Parity

| Good (Required) | Bad (Forbidden) |
| --- | --- |
| Reject empty paths, leading/trailing `/` or `\`, null bytes, `.`/`..`, and symlink escapes outside canonical `rootDir` on all disk operations | Deleting/writing partial batches before validating every path, or following symlinks out of `rootDir` |
| Enforce `CAP_FS_WRITE` on all mutators (`tree`, `remove`, `rollback`, `inject`, `ephemeral`, `sweep`) while allowing read-only `plan` and `dryRun: true` | Bypassing capability checks |
| Default `overwrite: false`; `rollback` preserves manually edited files unless `force: true`; `ephemeral` removes only files it created | Clobbering or deleting pre-existing user files |
| Validate JIT pointer headers (`jit_map_from_entries_checked`, `jit_is_tracked_header`) | Unchecked pointer casts on wrong argument types |
| Exact `JIT` vs `--eval-oracle` parity including depth errors (`kCodegenMaxDepth = 64`) | Silent truncation at mismatched bridge depths |
| Zero external dependencies, pure C++26, zero compiler warnings, no custom `-Wl,` linker flags | External library deps, warnings, or tautological tests |
