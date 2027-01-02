# G019 - Universal Polyglot Codegen & Project Scaffolding (`stdlib codegen`)

- **ID**: `G019`
- **Status**: `achieved`
- **Created**: `2027-01-02T00:15:14+00:00`
- **Achieved**: `2027-01-02T00:22:00+00:00`
- **Last verified**: `2027-01-02T00:22:00+00:00`

## Goal

Build a pure C++26, zero-external-dependency standard library module **`import stdlib codegen as cdg`** enabling `nevaarize -e` and `.nva` scripts to generate valid, formatted source code across **14 programming languages** (`js`, `ts`, `php`, `html`, `py`, `go`, `rust`, `c`, `cpp`, `zig`, `bash`, `java`, `lua`, `nva`) and scaffold full MVP directory trees safely and atomically from compact declarative specs.

## Architecture

1. **Single Data-Driven Dialect Table** (`core/stdlib/src/codegen_dialects.cpp`): defines syntax rules (comments, braces/indentation, semicolons, type mappings, imports, class/struct/function/control-flow syntax) for all 14 languages.
2. **Layer 0 - Discovery**:
   - `cdg.languages()` -> `array<string>` (14 languages)
   - `cdg.hasLanguage(lang)` -> `int` (`1` or `0`)
   - `cdg.presets()` -> `array<string>` (6 MVP presets)
3. **Layer 1 - Universal Structured Emitters** (`core/stdlib/src/codegen_emit.cpp`):
   - `cdg.module(lang, spec)`
   - `cdg.class(lang, spec)`
   - `cdg.fn(lang, spec)`
   - `cdg.ifElse(lang, spec)`
   - `cdg.match(lang, spec)`
   - `cdg.loop(lang, spec)`
   - `cdg.tryCatch(lang, spec)`
   - `cdg.html(node)`
   - Nestable statement IR (`let`, `assign`, `call`, `return`, `raw`, `if`, `loop`, `match`, `try`) with depth guard (`64`).
4. **Layer 2 - Atomic Tree Builder & MVP Presets** (`core/stdlib/src/codegen_presets.cpp`):
   - `cdg.tree(rootDir, manifest [, opts])` with `dryRun`, `overwrite: false` default, `CAP_FS_WRITE` capability gating, anti path-traversal (`..` / absolute paths rejected fail-closed), and atomic file writes (`WriteFileAtomic`).
   - `cdg.project(preset, spec)` returning manifests for `laravel-mvp`, `nextjs-mvp`, `go-api`, `rust-cli`, `cpp-app`, and `nva-cli`.

## Safety & Contract

- Pure emitters (`languages`, `hasLanguage`, `presets`, `module`, `cls`, `fn`, `ifElse`, `match`, `loop`, `tryCatch`, `html`, `project`) never touch disk.
- `cdg.tree` fails closed when `CAP_FS_WRITE` is missing (unless `dryRun` is truthy), rejects path traversal outside `rootDir`, and skips existing files unless `overwrite` is true.
- Strict zero external dependencies, pure C++26, `-Wall -Wextra -Wpedantic` with zero warnings, and no custom `-Wl,` linker flags.

## Definition of Done

- [x] `stdlib codegen` implemented in `core/stdlib/` and bridged in JIT and `--eval-oracle`.
- [x] Registered in `core/src/grammar_registry.cpp` and documented in `docs/stdlib/codegen.md` + `nevaarize docs module codegen --json` (`23` modules).
- [x] Plain `make CXX=clang++-19 -j$(nproc) release` builds cleanly with zero warnings and passes dependency policy linkage audit.
- [x] `20/20` distinct, non-redundant `.nva` tests (`camelCase`, no underscores, no leading digits) pass across `-grammar`, `--eval-oracle`, and `JIT` covering all 14 languages, nested control flow, HTML escaping, raw escape hatch, `dryRun`, path-traversal rejection, anti-overwrite, atomic tree creation, all 6 MVP presets, and invalid input handling.
- [x] All changes committed and pushed cleanly to `origin/devv` and `origin/main`.
