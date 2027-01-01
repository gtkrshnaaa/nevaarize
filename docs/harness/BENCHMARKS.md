# Backend and Headless JSON Harness Benchmarks

Environment: Linux x86-64 Docker sandbox `nevaarize-test:latest`, 50 percent free host CPU and RAM cap, static release build with `-flto` (`-Oz` cold units, `-Os` hot runtime/stdlib units) and `-march=x86-64-v2 -mtune=generic`. Toolchains available inside the sandbox: Python 3, Node.js 18, Go 1.22, Rust 1.75.

All runs use the strict default IEEE-754 sequential float semantics. `NEVAARIZE_FLOAT_REASSOC` is not enabled for these benchmarks.

Language-level multi-runtime comparison reports:

- Strict sequential IEEE-754 default: [battle_report_strict.txt](../../benchmarks/languagebench/battle_report_strict.txt)
- Opt-in `NEVAARIZE_FLOAT_REASSOC=1` reassociation: [battle_report.txt](../../benchmarks/languagebench/battle_report.txt)

Every language benchmark now accumulates and verifies final state before printing a result: Integer Add adds `i & 65535`, String Concat checks length, Array Push checks length and last value, Struct Access accumulates field values, and Double Arith checks the bounded result. Any mismatch exits non-zero, so dead-code elimination, loop collapse, or a wrong answer fails the battle. The prior unchecked loop numbers are retired because they could be optimized away.

The strict-default report records Nevaarize at 16,294M Integer Add ops/sec, 2,088M Double Arith ops/sec, 2,912M String Concat ops/sec, 826M Array Push ops/sec, 4,072M Struct Access ops/sec, and 7,468 KB peak RSS. The opt-in reassociation report records 15,258M Double Arith ops/sec for the explicit benchmark mode while keeping strict sequential semantics as the default. Reproduce both reports inside the sandbox with `BENCH_REPORT_FILE` under `./scripts/test.sh shell`; run the short contract gate with `./scripts/test.sh performance`. The long-lived goal for the exhaustive 300+ category matrix against C, C++, Rust, Zig, Go, LuaJIT, PHP 8 JIT, and Node.js is tracked in [`goals/G001-exhaustive-cross-language-benchmark-matrix.md`](../../goals/G001-exhaustive-cross-language-benchmark-matrix.md). The matrix catalog, checksummed nine-language target implementations, rotating-round runner, and latest published results live under [`benchmarks/`](../../benchmarks/README.md); run `./scripts/test.sh benchmarks-audit` for catalog gates or `./scripts/test.sh benchmarks` for the full matrix.

Reproduce the harness benchmarks inside the sandbox:

```bash
./scripts/test.sh harness-bench
```

Reproduce the comparative HTTP backend benchmark inside the sandbox:

```bash
./scripts/test.sh shell <<'EOF'
python3 tests/backend/run_http_benchmark.py --bin ./bin/nevaarize \
  --rounds 7 --warmup 500 --target-seconds 1.0 --hold-ms 150 \
  --implementations nevaarize,go,rust,node,python
EOF
```

## Nevaarize Stdlib Workloads

Measured by `tests/harness/run_benchmarks.py`:

| Workload | Measured |
|:---|:---|
| Buffer append 200,000 chunks | 4 ms, 200,000 bytes |
| String concat 4,000 appends | 1 ms, 8,000 bytes |
| Split 16,000 byte CSV line 100 times | 8 ms, 2,001 parts per split |
| Replace 200 times over 16,000 bytes | 6 ms, 16,000 bytes output |
| Strict JSON parse 1 KB 1,000 times | 1 ms |
| JSON deterministic stringify 1 KB 1,000 times | 1 ms |
| JSON tokenize 1 KB 500 times | 5 ms, 4,500 tokens total |
| Benchmark process peak RSS | 3,020 KB |

## Protocol Roundtrip: Request/Response Echo

300 sequential JSON-RPC style echo frames over stdin/stdout, same host and sandbox:

| Implementation | Elapsed | Messages/sec | Relative to Nevaarize |
|:---|:---|:---|:---|
| Rust 1.75 reference | 4.64 ms | 64,722 | 1.13x |
| Nevaarize reference harness | 5.25 ms | 57,196 | 1.00x |
| Go 1.22 reference | 6.68 ms | 44,918 | 0.79x |
| Python 3 reference | 15.96 ms | 18,796 | 0.33x |
| Node.js 18 reference | 251.51 ms | 1,193 | 0.02x |

Reference harness implementations live in `tests/harness/reference_echo.py`, `reference_echo.js`, `reference_echo.go`, and `reference_echo.rs`. Go and Node use their standard JSON libraries, Python uses `json`, and Rust uses a minimal standard-library parser specialized for the benchmark envelope because no external crates are installed in the sandbox. Nevaarize uses strict UTF-8 JSON parsing, deterministic sorted-key serialization, and a locked native frame writer.

## JSON Parse/Serialize Reference

1 KB payload, 1,000 iterations:

| Operation | Python reference | Nevaarize |
|:---|:---|:---|
| Parse | 1.95 ms | 1 ms |
| Stringify | 4.20 ms | 1 ms |

## Comparative HTTP Backend Benchmark

Fixture: `tests/backend/fixtures/httpBenchServer.nva` with a prebuilt static `/health` route and a dynamic JSON `/echo` route. Workload: 8 keep-alive client threads, 500 warmup requests, target 1 second of measured traffic per round, 7 rounds, rotating implementation order per round, and a fresh server process per implementation per round for deterministic RSS and CPU accounting.

Methodology:

- CPU microseconds per request are derived from the server process task set sampled immediately before the measured load and while connections remain held open after completion, so per-connection thread lifecycles are counted completely.
- Peak RSS is `VmHWM` sampled before server shutdown for each fresh round; the table reports the median round peak.
- The load generator uses persistent connections, parses response framing in place without per-request heap allocations, and uses blocking socket reads with `SO_RCVTIMEO` instead of a poll syscall per read.
- Throughput in a shared sandbox fluctuates with host scheduling; CPU per request and peak RSS are the stable cross-language comparisons in addition to median requests per second. The sandbox enforces a hard CPU quota derived from 50 percent of free host CPUs, so independent runs shift absolute RPS while preserving relative standing.

| Mode | Implementation | Median RPS | CPU (us/request) | Peak RSS (KB) |
|:---|:---|---:|---:|---:|
| `/health` | **Nevaarize** | 317,221 | **5.18** | 3,472 |
| `/health` | Go | 175,601 | 17.17 | 14,520 |
| `/health` | Rust | **327,783** | 6.33 | **2,640** |
| `/health` | Node.js | 98,296 | 19.26 | 109,328 |
| `/health` | Python 3 | 188 | 130.00 | 19,956 |
| `/echo` | **Nevaarize** | 298,969 | **5.76** | 3,556 |
| `/echo` | Go | 166,243 | 18.81 | 14,784 |
| `/echo` | Rust | **332,396** | 6.52 | **2,712** |
| `/echo` | Node.js | 78,564 | 22.01 | 84,204 |
| `/echo` | Python 3 | 188 | 150.00 | 19,896 |

Nevaarize and Rust are within run-to-run throughput noise in this shared sandbox (about 3 percent on `/health` and 10 percent on `/echo` in this 7-round run). Nevaarize leads all references on CPU per request in both modes and keeps peak RSS far below Go, Node.js, and Python, while staying within about 0.8 MiB of Rust. Across repeated runs throughput crosses over between Nevaarize and Rust; CPU per request and RSS remain the stable comparison signals.

## Architecture Changes Reflected Here

- HTTP keep-alive workers use a cgroup and memory-budget-aware worker count, a lock-free idle requeue fast path with one-lock handoff for queued connections, prebuilt static route wire responses, single-read stack-buffer request parsing without intermediate string copies, SSE header scanning with fast whitespace trimming, inline small request bodies, direct Linux socket syscalls on the request path, and raw thread-local response buffers.
- Release code links hot objects together with size-aware LTO (`-Oz` cold, `-Os` hot), keeping code and unwind metadata compact for lower peak RSS.
- Locale-bound C++ iostreams, filesystem paths, and printf/strtod formatting were replaced with compact stdio/POSIX helpers, a C-locale time formatter, and a fast exact decimal parser with a `strtod` fallback for edge ranges.
- GC workers use lazy payload lookup tables, 128-allocation arena collection thresholds, byte ownership bitmaps, and flagged free lists, reducing both RSS and collection pause overhead. OOM error paths format messages on the stack and reuse per-thread direct JSON array scratch so caught OOM longjmps do not leak C++ heap allocations.
- JIT HTTP response construction copies a prebuilt response map image, map literal templates use specialized size-class copies, and stack-bounds initialization is checked inline once per worker thread.
- Deterministic callgrind instruction totals for 2,000 echo requests on one worker dropped from 13.48M at checkpoint start to about 7.49M, and `/health` dropped from 5.29M to about 2.60M.

## Notes

- Buffer appends run in amortized linear time because capacity grows geometrically and output is built in native memory.
- String split and replace avoid prefix erasing and repeated full-string copies.
- JSON parser validates UTF-8, escape sequences, surrogate pairs, number grammar, and nesting depth; JSON stringify writes directly into a pre-reserved output buffer with sorted map keys.
- Harness roundtrip numbers include pipe syscall and Python client serialization overhead. The Nevaarize reference harness emits one locked frame write per response.
- Compiled Go and Rust reference binaries are built before timing so their numbers exclude compiler startup.
