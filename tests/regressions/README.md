# Permanent Regression Suite (`tests/regressions/`)

Every real bug fixed in Nevaarize MUST gain a permanent regression test in this directory before its task is closed. This prevents previously solved bugs from ever silently returning.

## Contract

1. **One bug = one regression case**: add a paired `<NNN>-<slug>.nva` and `<NNN>-<slug>.expected` (sequential zero-padded 3-digit ID).
2. **Nevaarize hygiene**: zero underscores in Nevaarize identifiers inside `.nva` files; keep each test minimal, deterministic, and fast.
3. **Header metadata**: start each `.nva` file with comments documenting:
   - `Regression: <NNN> - <short title>`
   - `Fix: <commit hash or task id>`
   - `Root cause: <one-line description of what broke>`
4. **Three-way parity**: `runRegressions.nva` runs every case in three modes and requires identical stdout matching `<NNN>-<slug>.expected`:
   - Default optimized JIT (`./bin/nevaarize <file>`)
   - Unoptimized JIT (`./bin/nevaarize --jit-no-opt <file>`)
   - Reference C++26 AST evaluator oracle (`./bin/nevaarize --eval-oracle <file>`)

## Running

```bash
./bin/nevaarize tests/regressions/runRegressions.nva
```

## Registry

| ID | File | Fix | Summary |
|:---|:---|:---|:---|
| 001 | `001-tre-fib-rex-encoding.nva` | `0e21114` / task-235 | TRE loop returned 1 due to `REX.R=1` (`0x4E`) instead of `0x4A` on `lea rax, [rbx + r12]` |
| 002 | `002-fast-path-verifier-prologue.nva` | `0e21114` / task-235 | Dynamic binary recursion fast-path wrapper failed JIT verifier prologue check |
| 003 | `003-math-inline-sse-edge-cases.nva` | `c5a294a` / task-249 | Inline SSE2/SSE4.1 lowering for `Sqrt`/`Abs`/`Floor`/`Ceil`/`Trunc` parity on int, float, negative, zero, and NaN |
| 004 | `004-baremetal-eventfd-uintmax-guard.nva` | `f3f3a39` | `BaremetalRuntime::eventfdCreate` silently truncated `initial > UINT_MAX` instead of rejecting |
| 005 | `005-math-arsenal-richardson-brent-fft.nva` | `c5a294a` / task-249 | Richardson Simpson `Integrate`, Brent inverse quadratic `Root`, `IsPrime`, bit ops, and radix-2 `Fft`/`Ifft` round-trip |
| 006 | `006-licm-purity-and-zero-iter-guard.nva` | G010 / task-251 | Safe LICM hoists pure invariant calls/expressions with zero-iteration guard and mutation safety |
