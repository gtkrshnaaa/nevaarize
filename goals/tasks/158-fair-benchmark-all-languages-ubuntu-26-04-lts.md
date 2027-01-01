---
id: "158"
title: "Run fair benchmark against all benchmark languages on latest Ubuntu LTS"
type: "feature"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Run fair benchmark against all benchmark languages on latest Ubuntu LTS

## Description
Update the Docker sandbox to the latest Ubuntu LTS, install every benchmark language runtime and toolchain, run a fair same-environment benchmark comparison with optimal compiled-artifact execution, verify whether Nevaarize still leads all five metrics with the lowest peak RAM, and update README and battle report with the newest results.

## Acceptance Criteria
- [x] Docker base image updated to the latest Ubuntu LTS (26.04)
- [x] All benchmark languages available in Docker: C++, C, Rust, Zig, Go, Java, Node.js, PHP standard, PHP JIT, Lua 5.4, LuaJIT, Python 3
- [x] Benchmark runner compiles native artifacts before timing and uses identical resource-monitored execution
- [x] Complete same-run benchmark executed inside the 50% capped Docker sandbox
- [x] Nevaarize dominance and peak RAM verified against every benchmark language
- [x] README benchmark table and battle report updated with newest results and same formatting pattern
- [x] Sandbox build and verification gates pass on Ubuntu 26.04

## Context / Notes
- Target files: Dockerfile, languagebench/runComparison.sh, languagebench/bench_zig.zig, languagebench/BenchJava.java, languagebench/bench_go.go, languagebench/bench_lua.lua, languagebench/battle_report.txt, README.md, docs/index.html
- Dependencies: None for Nevaarize runtime. Docker image adds benchmark-only system toolchains and updates Clang runtime package for Ubuntu 26.04.

## Verification Evidence
- Docker image rebuilt from `ubuntu:26.04` with Clang 21.1.8, GCC 15.2.0, Rust 1.93.1, Zig 0.14.1, Go 1.26.8, OpenJDK 25.0.5.1, Node.js 22.22.1, PHP 8.5.4, Lua 5.4.8, LuaJIT 2.1, Python 3.14.4.
- Fairness controls: all compiled artifacts built before `/usr/bin/time` measurement, Go binary compiled before execution, every process pinned to CPU 0 with `taskset`, CPU 0 warmed for 3 seconds before the session and 0.5 seconds before each measured run, identical 50% free-capacity Docker sandbox.
- Final Ubuntu 26.04.1 LTS benchmark: Nevaarize leads all five metrics and lowest peak RAM at 7,724 KB.
  - Integer Add: 31,152,806,165 ops/sec (next: Go 8,075,341,906)
  - Double Arith: 15,130,534,144 ops/sec (next: Go 7,758,680,217)
  - String Concat: 3,085,581,693 ops/sec (next: Zig 1,628,362,161)
  - Array Push: 895,078,856 ops/sec (next: Zig 453,980,455)
  - Struct Access: 128,152,881,261 ops/sec (next: Go 8,291,513,702)
  - Peak RAM: 7,724 KB (next lowest: Zig 7,828 KB)
- Full battle record updated at `languagebench/battle_report.txt`; README table and docs/index.html performance section updated with exact latest results.
- `./scripts/test.sh clean-build`: passed on Ubuntu 26.04 with static release binary and dependency policy audit.
- `./scripts/test.sh verify`: full pipeline passed on Ubuntu 26.04; adequacy 100/100, differential 10000/10000, ASan/LSan 14/14, UBSan 14/14, stress-GC 14/14, Valgrind clean, examples 1265/1265.
- Fixed GC-rooting defect exposed by Ubuntu 26.04 stress-GC in `jit_string_split` via `ScopedGCLock`; `stress-gc-suite` passes 14/14.
