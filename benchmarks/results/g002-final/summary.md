# G001 Cross-Language Benchmark Matrix Summary

- Generated: 2026-12-24T01:28:16Z
- Categories: 321 across 16 domains
- Targets: nevaarize, c, cpp, rust, zig, go, luajit, php, node
- Rounds per measurement: 101 (warmup plus median across rotating target order)
- Measured applicable pairs: 2849
- Declared not_applicable pairs with explicit reasons: 40
- Checksum parity: verified for every applicable pair across all targets and rounds
- Catalog SHA-256: `bf6e98ddbc4d1e9ce4def765175bc70d78bb9accf135882b0837d36ded35938a`

## Coverage by Domain

| Domain | Categories |
|:---|---:|
| numeric | 28 |
| arrays | 28 |
| strings | 28 |
| collections | 28 |
| memory | 14 |
| functions | 28 |
| compiler_runtime | 3 |
| concurrency | 5 |
| io_storage | 14 |
| network | 14 |
| systems_security | 14 |
| backend | 19 |
| graphics | 14 |
| ml | 14 |
| algorithms | 56 |
| reliability | 14 |

## Pair Coverage by Target

| Target | Measured | Not applicable |
|:---|---:|---:|
| nevaarize | 321 | 0 |
| c | 316 | 5 |
| cpp | 316 | 5 |
| rust | 316 | 5 |
| zig | 316 | 5 |
| go | 321 | 0 |
| luajit | 311 | 10 |
| php | 316 | 5 |
| node | 316 | 5 |

## Peak Resident Memory

| Target | Batch Peak RSS (KiB median) | Startup Peak RSS (KiB) |
|:---|---:|---:|
| nevaarize | 3216 | 1204 |
| c | 3600 | 1840 |
| cpp | 5048 | 3892 |
| rust | 4428 | 2308 |
| zig | 3328 | 1504 |
| go | 8648 | 2376 |
| luajit | 11676 | 2812 |
| php | 27556 | 23716 |
| node | 79100 | 57788 |

## Methodology

- Every applicable target reads the same deterministic workload requests and emits
  a checksum modulo 1000003 plus its own monotonic elapsed nanoseconds.
- Each target executes one unmeasured warmup and one timed run per request per round,
  rejects warmup/run checksum disagreement, and verifies final-state invariants.
- The runner repeats rounds with rotated target order and takes the median timing.
- External runtime probes measure complete target process startup and noop checksum
  execution wall time in milliseconds; each round takes the median of nine probe
  processes and the median across rounds is reported.
- Startup peak RSS is measured directly from three target processes with the same CPU
  affinity and no wrapper process, and the median is reported.
- Any checksum mismatch, missing result, malformed line, or non-zero target exit fails
  the runner and prevents publication of results.

Full per-category and per-target data lives in `results.json` and `summary.csv`.
