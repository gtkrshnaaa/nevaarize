# Headless JSON Harness Benchmarks

Environment: Linux x86-64 Docker sandbox `nevaarize-test:latest`, 50 percent free host CPU and RAM cap, release build with `-O3 -march=native`.

Reproduce inside the sandbox:

```bash
./scripts/test.sh harness-bench
```

## Nevaarize Stdlib Workloads

| Workload | Measured |
|:---|:---|
| Buffer append 200,000 chunks | 2 ms, 200,000 bytes |
| String concat 4,000 appends | 2 ms, 8,000 bytes |
| Split 16,000 byte CSV line 100 times | 14 ms, 2,001 parts per split |
| Replace 200 times over 16,000 bytes | 4 ms, 16,000 bytes output |
| Strict JSON parse 1 KB 1,000 times | 2 ms |
| JSON deterministic stringify 1 KB 1,000 times | 3 ms |
| JSON tokenize 1 KB 500 times | 7 ms, 4,500 tokens total |
| Benchmark process peak RSS | 11,724 KB |

## Protocol Roundtrip: Request/Response Echo

300 sequential JSON-RPC style echo frames over stdin/stdout:

| Implementation | Elapsed | Messages/sec |
|:---|:---|:---|
| Nevaarize reference harness | 8.31 ms | 36,110 |
| Python reference harness | 19.04 ms | 15,757 |

## JSON Parse/Serialize Reference

1 KB payload, 1,000 iterations in sandbox Python:

| Operation | Python reference | Nevaarize |
|:---|:---|:---|
| Parse | 2.08 ms | 2 ms |
| Stringify | 4.58 ms | 3 ms |

## Notes

- Buffer appends run in amortized linear time because capacity grows geometrically and output is built in native memory.
- String split and replace avoid prefix erasing and repeated full-string copies.
- JSON parser validates UTF-8, escape sequences, surrogate pairs, number grammar, and nesting depth; JSON stringify writes directly into a pre-reserved output buffer with sorted map keys.
- Harness roundtrip numbers include pipe syscall and request serialization overhead on the Python client side. The Nevaarize reference harness emits one locked frame write per response.
- The Docker sandbox includes Python 3, Node.js, Go, and Rust toolchains. The benchmark runner compiles the Go and Rust reference harnesses before timing, and skips a runtime only if its compiler is unavailable.
- Reference harness implementations live in `tests/harness/reference_echo.py`, `reference_echo.js`, `reference_echo.go`, and `reference_echo.rs`.
