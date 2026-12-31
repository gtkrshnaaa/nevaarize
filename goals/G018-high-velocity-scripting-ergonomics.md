# G018: High-Velocity Scripting Ergonomics (Zero Breaking Changes, Performance-First)

- **Status**: achieved
- **Created**: 2026-12-31T02:12:16Z
- **Achieved**: 2026-12-31T02:33:00Z
- **Target Version**: `v0.11.0` (staying on `v0.x`, never `v1`)
- **Branches**: `devv` and `main` (full push + annotated tag + GitHub Release + live `curl -fsSL` verify)

## Objective

Deliver full Python-level daily Linux x86-64 scripting ergonomics inside the single `nevaarize` binary while preserving Nevaarize's syntax identity (`{}` blocks, typed-first optional types, camelCase, zero underscores, zero breaking changes) and maintaining or improving runtime performance across `JIT`, `--eval-oracle`, and `True AOT`.

## Definition of Done (14 Features + Full Verification)

1. **Single-quoted & triple single-quoted strings**: `'...'`, `r'...'`, `'''...'''`, `r'''...'''` (lexer-level, zero runtime overhead).
2. **Compound assignment**: `+=`, `-=`, `*=`, `/=`, `%=` (unboxed int/float & string fast-paths, single-eval LHS for member/index).
3. **Membership operators**: `in` and `not in` in expressions for strings, arrays, and maps (zero-copy scan / single lookup).
4. **F-string interpolation**: `f"..."`, `f'...'`, `f"""..."""`, `f'''...'''` with `{expr}` and `{{`/`}}` escapes (direct lowering, zero format-string parse overhead at runtime).
5. **Slicing & negative indexing**: `x[a:b]`, `x[:b]`, `x[a:]`, `x[-1]` on strings and arrays.
6. **Ternary conditional expression**: `cond ? a : b` (native branch lowering in JIT/eval/AOT, zero temp heap alloc).
7. **Chained comparisons**: `a < b < c` (short-circuit lowering).
8. **Map safe lookup**: `m.get(key, default)` (single hash lookup across JIT/eval/AOT).
9. **Default timeout on process helpers**: `sys.capture(prog, args)` (default `30000` ms) and `sys.runProcess(prog, args, input)` (default `30000` ms).
10. **Default function parameter values**: `function f(a: int, b: int = 10): int`.
11. **Destructuring assignment**: `[a, b] = arr` and `{exitCode, stdout} = res` (single RHS evaluation).
12. **Spread operator**: `[...a, ...b]` and `{...a, ...b}` in array and map literals.
13. **Zero-import `stdinLines()` builtin**: Reads stdin and returns array of lines (CRLF-safe).
14. **Arrow lambdas + `arr.map(fn)` / `arr.filter(fn)`**: `x => expr` and `(a, b) => expr` lowered cleanly for high-speed execution.

## Mandatory Quality Gates

- All existing suites pass with zero regressions (`tests/aot/runAotTests.nva` expanded with new parity tests, `examples/pointers` `120/120`, `-grammar` clean).
- **20-loop zero-error audit streak** covering all 14 new features across `-grammar`, `JIT`, `--eval-oracle`, and `True AOT`.
- Full documentation sync (`README.md`, `docs/index.html`, `docs/spec/*`, `docs/pages/*`, `core/src/docs_*.cpp`).
- Plain `make CXX=clang++-19 -j$(nproc) release` builds with **`ZERO WARNINGS`** and `[PASS] dependency policy`.
- Version bumped to `v0.11.0`, tagged from `main`, GitHub Release published, live `curl -fsSL` verified with **`ZERO WARNINGS`**, installed globally to `/usr/local/bin/nevaarize`.
- `agenticway` updated across all harnesses (`en/` & `id_en/`), pushed to `origin/devv` & `origin/main`, and `id_en` synced for Antigravity & OpenCode.
