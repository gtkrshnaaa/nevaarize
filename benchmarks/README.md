# G001 Cross-Language Benchmark Matrix

This directory implements the persistent goal [`G001`](../goals/G001-exhaustive-cross-language-benchmark-matrix.md): an exhaustive checksummed benchmark matrix of at least 300 categories across 16 computing domains and nine target languages.

## Targets

The catalog applies exactly these target implementations:

- Nevaarize
- C (GCC)
- C++ (G++)
- Rust
- Zig
- Go
- LuaJIT
- PHP 8 with JIT enabled
- Node.js

Python, Java, PHP without JIT, Lua 5.4 without JIT, and other runtimes are excluded from the primary matrix. Targets that lack a required primitive declare an explicit `not_applicable` reason per category.

## Layout

- `catalog/generate_catalog.py`: deterministic catalog generator.
- `catalog/categories.json`: generated 321-category catalog across all 16 domains.
- `catalog/audit_catalog.py`: schema, uniqueness, domain coverage, target partition, and applicability audit.
- `targets/<language>/bench_matrix.*`: checksummed implementations of every applicable operation.
- `runners/run_matrix.py`: builds targets, runs rotating rounds with warmup, verifies checksum parity, and publishes results.
- `results/latest/summary.md`, `summary.csv`, `results.json`: latest verified matrix output.

## Protocol

Every target reads `<op> <n> <seed>` lines from standard input and emits `<op> <n> <seed> <checksum> <elapsed_ns>` lines. Each request executes one unmeasured warmup and one timed run. A target exits non-zero if the warmup and measured checksums disagree, if a checksum falls outside `[0, 1000003)`, or if an applicable final-state invariant fails.

The runner:

1. Audits the catalog.
2. Compiles or validates all nine target implementations inside the resource-capped Docker sandbox.
3. Executes repeated rounds with rotated target order.
4. Collects in-process nanosecond timings for workloads and wall-clock milliseconds for external runtime startup probes.
5. Verifies that every applicable target produced identical checksums across rounds and across languages.
6. Rejects missing results, malformed lines, non-zero target exits, or checksum mismatches.
7. Writes `results.json`, `summary.csv`, and `summary.md` under `benchmarks/results/latest/`.
8. Runs `runners/gate_matrix.py` against the preserved G002 final 101-round baseline: strict checksum parity, best uncontended sample first-place checks for timing categories, strict batch/startup RSS limits, and normalized startup latency checks against the same-run C control with a bounded host-noise tolerance.

## Commands

```bash
./scripts/test.sh benchmarks
./scripts/test.sh benchmarks-audit
./scripts/test.sh goals
```

`./scripts/test.sh benchmarks` performs the full matrix run and publishes results. `benchmarks-audit` runs the catalog audit and self-tests, and is also wired into `./scripts/test.sh all` and `./scripts/test.sh verify`.
