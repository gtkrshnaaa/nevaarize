# Backend and Headless JSON Harness Benchmarks

Environment: Linux x86-64 Docker sandbox `nevaarize-test:latest`, 50 percent free host CPU and RAM cap, static release build with `-flto` (`-Oz` cold units, `-Os` hot runtime/stdlib units) and `-march=x86-64-v2 -mtune=generic`. Toolchains available inside the sandbox: Python 3, Node.js 18, Go 1.22, Rust 1.75.

All runs use the strict default IEEE-754 sequential float semantics. `NEVAARIZE_FLOAT_REASSOC` is not enabled for these benchmarks.

Language-level multi-runtime comparison reports:

- Strict sequential IEEE-754 default: [battle_report_strict.txt](../../languagebench/battle_report_strict.txt)
- Opt-in `NEVAARIZE_FLOAT_REASSOC=1` reassociation: [battle_report.txt](../../languagebench/battle_report.txt)

The strict-default report records Nevaarize at 25,130M Integer Add ops/sec, 1,676M Double Arith ops/sec, 2,374M String Concat ops/sec, 689M Array Push ops/sec, 103,168M Struct Access ops/sec, and 7.27 MB peak RSS. The opt-in reassociation report records 11,916M Double Arith ops/sec for the explicit benchmark mode while keeping strict sequential semantics as the default. Reproduce both reports inside the sandbox with `BENCH_REPORT_FILE` under `./scripts/test.sh shell`; run the short contract gate with `./scripts/test.sh performance`.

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
| `/health` | **Nevaarize** | 343,747 | **5.92** | **2,536** |
| `/health` | Go 1.22 | 193,567 | 17.55 | 14,508 |
| `/health` | Rust 1.75 | **346,885** | 6.49 | 2,620 |
| `/health` | Node.js 18 | 91,198 | 21.75 | 90,812 |
| `/health` | Python 3 | 163 | 140.00 | 19,536 |
| `/echo` | **Nevaarize** | **324,736** | **6.37** | 2,612 |
| `/echo` | Go 1.22 | 155,657 | 21.84 | 14,748 |
| `/echo` | Rust 1.75 | 303,875 | 8.39 | **2,600** |
| `/echo` | Node.js 18 | 45,001 | 42.77 | 81,600 |
| `/echo` | Python 3 | 188 | 150.00 | 19,664 |

Nevaarize ties the Rust reference on `/health` throughput (0.9 percent difference) and leads it on `/echo` throughput in this run. It leads all references on CPU per request in both modes, has the lowest `/health` peak RSS, and matches Rust within 12 KB (0.5 percent) on `/echo` peak RSS while beating Go, Node.js, and Python by large margins across every metric. Across repeated runs individual rounds cross over between Nevaarize and Rust on throughput; Nevaarize consistently stays at or below Rust on CPU per request and within memory noise on peak RSS.

## Architecture Changes Reflected Here

- HTTP keep-alive workers use a cgroup-aware worker count, a lock-free idle requeue fast path with one-lock handoff for queued connections, prebuilt static route wire responses, single-read stack-buffer request parsing without intermediate string copies, SSE header scanning with fast whitespace trimming, inline small request bodies, direct Linux socket syscalls on the request path, and raw thread-local response buffers.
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
