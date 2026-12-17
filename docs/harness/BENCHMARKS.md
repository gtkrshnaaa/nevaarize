# Backend and Headless JSON Harness Benchmarks

Environment: Linux x86-64 Docker sandbox `nevaarize-test:latest`, 50 percent free host CPU and RAM cap, static release build with `-flto` (`-Oz` cold units, `-Os` hot runtime/stdlib units) and `-march=x86-64-v2 -mtune=generic`. Toolchains available inside the sandbox: Python 3, Node.js 18, Go 1.22, Rust 1.75.

All runs use the strict default IEEE-754 sequential float semantics. `NEVAARIZE_FLOAT_REASSOC` is not enabled for these benchmarks.

Reproduce the harness benchmarks inside the sandbox:

```bash
./scripts/test.sh harness-bench
```

Reproduce the comparative HTTP backend benchmark inside the sandbox:

```bash
./scripts/test.sh shell <<'EOF'
python3 tests/backend/run_http_benchmark.py --bin ./bin/nevaarize \
  --rounds 5 --warmup 500 --target-seconds 1.0 --hold-ms 150 \
  --implementations nevaarize,go,rust,node,python
EOF
```

## Nevaarize Stdlib Workloads

Measured by `tests/harness/run_benchmarks.py`:

| Workload | Measured |
|:---|:---|
| Buffer append 200,000 chunks | 4 ms, 200,000 bytes |
| String concat 4,000 appends | 3 ms, 8,000 bytes |
| Split 16,000 byte CSV line 100 times | 8 ms, 2,001 parts per split |
| Replace 200 times over 16,000 bytes | 6 ms, 16,000 bytes output |
| Strict JSON parse 1 KB 1,000 times | 1 ms |
| JSON deterministic stringify 1 KB 1,000 times | 1 ms |
| JSON tokenize 1 KB 500 times | 6 ms, 4,500 tokens total |
| Benchmark process peak RSS | 2,956 KB |

## Protocol Roundtrip: Request/Response Echo

300 sequential JSON-RPC style echo frames over stdin/stdout, same host and sandbox:

| Implementation | Elapsed | Messages/sec | Relative to Nevaarize |
|:---|:---|:---|:---|
| Rust 1.75 reference | 5.54 ms | 54,163 | 1.22x |
| Nevaarize reference harness | 6.73 ms | 44,578 | 1.00x |
| Go 1.22 reference | 6.92 ms | 43,374 | 0.97x |
| Python 3 reference | 21.15 ms | 14,183 | 0.32x |
| Node.js 18 reference | 265.35 ms | 1,130 | 0.03x |

Reference harness implementations live in `tests/harness/reference_echo.py`, `reference_echo.js`, `reference_echo.go`, and `reference_echo.rs`. Go and Node use their standard JSON libraries, Python uses `json`, and Rust uses a minimal standard-library parser specialized for the benchmark envelope because no external crates are installed in the sandbox. Nevaarize uses strict UTF-8 JSON parsing, deterministic sorted-key serialization, and a locked native frame writer.

## JSON Parse/Serialize Reference

1 KB payload, 1,000 iterations:

| Operation | Python reference | Nevaarize |
|:---|:---|:---|
| Parse | 2.25 ms | 1 ms |
| Stringify | 4.05 ms | 1 ms |

## Comparative HTTP Backend Benchmark

Fixture: `tests/backend/fixtures/httpBenchServer.nva` with a prebuilt static `/health` route and a dynamic JSON `/echo` route. Workload: 8 keep-alive client threads, 500 warmup requests, target 1 second of measured traffic per round, 5 rounds, rotating implementation order per round, and 5 fresh server processes per round for deterministic RSS and CPU accounting.

Methodology:

- CPU microseconds per request are derived from the server process task set sampled immediately before the measured load and while connections remain held open after completion, so per-connection thread lifecycles are counted completely.
- Peak RSS is `VmHWM` sampled before server shutdown for each fresh round; the table reports the median round peak.
- The load generator uses persistent connections, parses response framing in place without per-request heap allocations, and uses blocking socket reads with `SO_RCVTIMEO` instead of a poll syscall per read.
- Throughput in a shared sandbox fluctuates with host scheduling; CPU per request and peak RSS are the stable cross-language comparisons in addition to median requests per second.

| Mode | Implementation | Median RPS | CPU (us/request) | Peak RSS (KB) |
|:---|:---|---:|---:|---:|
| `/health` | **Nevaarize** | **344,361** | **5.86** | **2,552** |
| `/health` | Go 1.22 | 188,602 | 18.11 | 14,768 |
| `/health` | Rust 1.75 | 366,539 | 6.23 | 2,620 |
| `/health` | Node.js 18 | 93,735 | 19.62 | 89,008 |
| `/health` | Python 3 | 164 | 150.00 | 19,556 |
| `/echo` | **Nevaarize** | **332,034** | **6.25** | **2,628** |
| `/echo` | Go 1.22 | 180,786 | 19.03 | 14,792 |
| `/echo` | Rust 1.75 | 338,690 | 6.44 | 2,704 |
| `/echo` | Node.js 18 | 71,966 | 23.24 | 79,672 |
| `/echo` | Python 3 | 195 | 140.00 | 19,608 |

Nevaarize leads all references on CPU per request and peak RSS in both modes and is within measurement variance of the Rust reference on throughput (echo within about 2 percent, health within about 6 percent, with individual rounds crossing over in both directions). It leads Go, Node.js, and Python by large margins on throughput, CPU, and RAM.

## Architecture Changes Reflected Here

- HTTP keep-alive workers use a cgroup-aware worker count, one-lock requeue-and-take handoff, prebuilt static route wire responses, incremental header parsing, inline small request bodies, and raw thread-local response buffers.
- Release code links hot objects together with size-aware LTO (`-Oz` cold, `-Os` hot), keeping code and unwind metadata compact for lower peak RSS.
- Locale-bound C++ iostreams, filesystem paths, and printf/strtod formatting were replaced with compact stdio/POSIX helpers, a C-locale time formatter, and a fast exact decimal parser with a `strtod` fallback for edge ranges.
- GC workers use lazy payload lookup tables, 128-allocation arena collection thresholds, byte ownership bitmaps, and flagged free lists, reducing both RSS and collection pause overhead.
- Deterministic callgrind instruction totals for 2,000 echo requests on one worker dropped from 13.48M at checkpoint start to about 7.95M, and `/health` dropped from 5.29M to about 2.95M.

## Notes

- Buffer appends run in amortized linear time because capacity grows geometrically and output is built in native memory.
- String split and replace avoid prefix erasing and repeated full-string copies.
- JSON parser validates UTF-8, escape sequences, surrogate pairs, number grammar, and nesting depth; JSON stringify writes directly into a pre-reserved output buffer with sorted map keys.
- Harness roundtrip numbers include pipe syscall and Python client serialization overhead. The Nevaarize reference harness emits one locked frame write per response.
- Compiled Go and Rust reference binaries are built before timing so their numbers exclude compiler startup.
