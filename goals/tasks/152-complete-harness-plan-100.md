# Task 152: Complete Full Harness Runtime Plan to 100/100

Status: done
Type: feat
Issues: remaining plan milestones after task-151

## Acceptance Criteria
- [x] Runtime scoping semantics fixed and regression-tested
- [x] Stateful incremental JSON parser with chunked feed and error offsets
- [x] Safe zero-copy string view handles for token slices
- [x] Unix socket transport and HTTP adapter for harness
- [x] Native session/job registry with backpressure and cooperative cancellation
- [x] Worker process isolation with timeout and resource limits
- [x] Capability sandbox controls for filesystem, network, and environment access
- [x] Fuzz target for JSON parser/tokenizer
- [x] Release packaging script and verifiable artifact checksums
- [x] Node, Go, and Rust benchmark reference harnesses plus comparative results
- [x] Full verification suites, docs, benchmarks, and pushes to devv and main

## Verification Evidence
- Syntax freeze preserved: `lexer.cpp`, `parser.cpp`, `ast.hpp`, `token.hpp`, `parser.hpp`, and `lexer.hpp` are untouched. Only stdlib modules, internal runtime, static analyzer module registration, docs, tests, and packaging changed.
- Harness suite passes all tests: unitStdlib, bufferLimit, protocol tests, job tests, unix transport test, http transport test, worker isolation test, capability test, invalid utf8 test, async frame test, truncation/eof tests.
- Golden, negative, torture suites: 23/23 passed.
- Differential harness: 100/100 checked without mismatch.
- ASan/LSan golden+torture: 14/14 passed.
- UBSan golden+torture: 14/14 passed (after adding missing UBSan dependency includes to Makefile).
- STRESS_GC golden+torture: 14/14 passed.
- Fuzz targets built and ran in portable ASan driver mode: frontend 10,376 mutations, JIT 1,069 mutations, JSON 15,379 mutations, 0 crashes.
- Benchmarks in sandbox: Nevaarize echo 32,382 msg/s vs Go 53,337, Rust 44,863, Python 16,976, Node 4,350. Buffer append 200k 3 ms, JSON parse 1k 4 ms, stringify 1k 3 ms.
- Package artifact created: `dist/nevaarize-harness-1.0.0-linux-x64.tar.gz`, refreshed SHA-256 `477fbd6d07bbd9d4b526ce436dc2bd5e3a3f62448235aff3017ab8fbb8243f96` after moving harness examples to `examples/harness/`.

## Context / Notes
- New stdlib functions cover streaming JSON handles, string view handles, transport control, capability bits, session/job registry, and isolated worker execution.
- Additional transports: Unix domain socket via harness runtime, HTTP adapter script at `examples/harness/httpHarness.nva`.
- Toolchain image now includes Node.js, Go, and Rust for comparative benchmarks inside the sandbox.
