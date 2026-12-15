# Headless JSON Harness Benchmarks

Environment: Linux x86-64 Docker sandbox `nevaarize-test:latest`, 50 percent free host CPU and RAM cap, release build with `-O3 -march=x86-64-v2 -mtune=generic`. Toolchains available inside sandbox: Python 3, Node.js 18, Go 1.22, Rust 1.75.

Reproduce inside the sandbox:

```bash
./scripts/test.sh harness-bench
```

## Nevaarize Stdlib Workloads

| Workload | Measured |
|:---|:---|
| Buffer append 200,000 chunks | 3 ms, 200,000 bytes |
| String concat 4,000 appends | 3 ms, 8,000 bytes |
| Split 16,000 byte CSV line 100 times | 19 ms, 2,001 parts per split |
| Replace 200 times over 16,000 bytes | 4 ms, 16,000 bytes output |
| Strict JSON parse 1 KB 1,000 times | 4 ms |
| JSON deterministic stringify 1 KB 1,000 times | 3 ms |
| JSON tokenize 1 KB 500 times | 7 ms, 4,500 tokens total |
| Benchmark process peak RSS | 11,468 KB |

## Protocol Roundtrip: Request/Response Echo

300 sequential JSON-RPC style echo frames over stdin/stdout, same host and sandbox:

| Implementation | Elapsed | Messages/sec | Relative to Nevaarize |
|:---|:---|:---|:---|
| Go 1.22 reference | 5.62 ms | 53,337 | 1.65x |
| Rust 1.75 reference | 6.69 ms | 44,863 | 1.39x |
| Nevaarize reference harness | 9.26 ms | 32,382 | 1.00x |
| Python 3 reference | 17.67 ms | 16,976 | 0.52x |
| Node.js 18 reference | 68.96 ms | 4,350 | 0.13x |

Reference harness implementations live in `tests/harness/reference_echo.py`, `reference_echo.js`, `reference_echo.go`, and `reference_echo.rs`. Go and Node use their standard JSON libraries, Python uses `json`, and Rust uses a minimal standard-library parser specialized for the benchmark envelope because no external crates are installed in the sandbox. Nevaarize uses strict UTF-8 JSON parsing, deterministic sorted-key serialization, and a locked native frame writer.

## JSON Parse/Serialize Reference

1 KB payload, 1,000 iterations:

| Operation | Python reference | Nevaarize |
|:---|:---|:---|
| Parse | 2.09 ms | 4 ms |
| Stringify | 2.95 ms | 3 ms |

## Notes

- Buffer appends run in amortized linear time because capacity grows geometrically and output is built in native memory.
- String split and replace avoid prefix erasing and repeated full-string copies.
- JSON parser validates UTF-8, escape sequences, surrogate pairs, number grammar, and nesting depth; JSON stringify writes directly into a pre-reserved output buffer with sorted map keys.
- Harness roundtrip numbers include pipe syscall and Python client serialization overhead. The Nevaarize reference harness emits one locked frame write per response.
- Compiled Go and Rust reference binaries are built before timing so their numbers exclude compiler startup.
