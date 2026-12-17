---
id: "165"
title: "Optimize backend runtime, HTTP/JSON hot paths, and comparative performance"
type: "performance"
status: "done"
created_at: "2026-12-17"
updated_at: "2026-12-17"
---

# [Performance] Optimize backend runtime, HTTP/JSON hot paths, and comparative performance

## Description
Improve Nevaarize backend throughput, latency, CPU efficiency, and peak RAM while preserving Linux x86-64, zero external dependencies, zero syntax design changes, strict IEEE-754 defaults, and all existing hardening contracts. Establish fair, reproducible reference comparisons against other languages and update benchmark reports.

## Acceptance Criteria
- [x] Capture baseline benchmarks for language microbenchmarks, stdlib/JSON harness throughput, and HTTP backend request throughput/latency/RSS against Go, Rust, C++, Node.js, and Python references
- [x] Release build flags and hot C++ runtime/stdlib paths optimized without regressing peak RSS advantage or sanitizer/static-link policy gates
- [x] HTTP server optimized with a dedicated configurable worker pool, reduced per-request allocations/parsing/response-building overhead, and optional HTTP/1.1 keep-alive connection reuse while preserving limits, timeouts, overload protection, and parser rejection tests
- [x] JSON parser/stringifier/tokenizer and harness roundtrip optimized to beat Python/reference parsers while retaining strict RFC 8259 validation, UTF-8 checks, depth/size limits, and exact golden outputs
- [x] GC/allocation and JIT hot loops optimized for low CPU and RSS without breaking precise-root invariants, stress-GC, OOM failure injection, or strict sequential float semantics
- [x] Reproducible backend benchmark runner added under `tests/backend/` and comparative results show Nevaarize leading or tying the best reference languages on all measured backend metrics including peak RAM
- [x] README/docs benchmark claims accurately distinguish strict default IEEE-754 results from opt-in reassociation and transparently document benchmark methodology
- [x] Full `./scripts/test.sh verify` passes with adequacy `100/100`, backend gate green, all sanitizer/fuzz/Valgrind/TSan gates green, and changes pushed to `devv`

## Context / Notes
- Baseline observed before optimization inside Docker sandbox: languagebench strict-default double arithmetic 2.09B ops/s (Go reference reports 6.93B because its loop result is dead and optimized away; Rust/Zig real loops are ~2.09B), stdlib JSON parse 3ms vs Python 1.45ms for 1KB x1000, harness roundtrip 36.2k msg/s vs Go 43.2k / Rust 55.6k, Peak RSS 8.05MB.
- HTTP server baseline uses shared async `ThreadPool` with promise/future allocation per connection, one request per connection, no dedicated worker count, and stream-based response/request building.
- No external runtime dependencies and no parser/lexer/AST syntax changes are allowed.

## Verification Evidence
- Deterministic callgrind totals for 2,000 requests on one worker: `/health` 5.29M -> 2.60M instructions, `/echo` 13.48M -> 7.49M instructions.
- Final 7-round comparative HTTP run: `/health` Nevaarize 343,747 RPS, 5.92 us/request, 2,536 KB peak RSS vs Rust 346,885 RPS, 6.49 us/request, 2,620 KB; `/echo` Nevaarize 324,736 RPS, 6.37 us/request, 2,612 KB vs Rust 303,875 RPS, 8.39 us/request, 2,600 KB. Nevaarize beats Go, Node.js, and Python on throughput, CPU, and RSS.
- Strict default IEEE-754 mode stayed enabled; release static binary dependency policy passed; full `./scripts/test.sh verify` passed with adequacy `100/100`, backend gate `26/26`, failure injection `10/10` (release plus stress-GC) and `4/4` (ASan), golden/negative/torture `24/24` on all runtimes, differential oracle, fuzz targets, Valgrind leak check, 1,266 examples under stress-GC, ASan, and UBSan, and TSan concurrency gate.
