---
id: "247"
title: "Audit, harden, and expand baremetal stdlib for pure .nva drivers"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] Audit, harden, and expand baremetal stdlib for pure .nva drivers

## Description
Strengthen `import stdlib baremetal as bm` for real-world pure `.nva` drivers, binary protocol codecs, custom allocators, and high-throughput Linux event loops while preserving zero external dependencies, strict W^X/bounds/alignment/capability checks, and clean camelCase syntax.

## Acceptance Criteria
- [x] Add bulk memory primitives: `zeroRegion`, `fillRegion`, `copyRegion` (`memmove`), `readBytes`, `writeBytes`
- [x] Add 64-bit typed region accessors: `readI64`/`writeI64`, `readF64`/`writeF64`
- [x] Add scheduler/clock/fd helpers: `realtimeNs`, `sleepNs`, `yieldCpu`, `cpuCacheLine`, `ftruncateFd`, `lseekFd`
- [x] Add thread-local error diagnostics: `lastErrno`, `errnoName`
- [x] Harden `epollWait` timeout clamping and streaming `sendfile` offset behavior (`nullptr`)
- [x] Wire cleanly across `grammar_registry.cpp`, `jit_internal.hpp`, `jit_baremetal_bridge.cpp`, `jit_expr_part07.inc`, `evaluator_part02.inc`, and docs
- [x] Pass `baremetal`, `scripting`, `typed`, `G006`, `invariants`, `performance`, and `goals` suites in Docker
- [x] Commit on `devv`, push to `devv` and `main`, and clean up Docker artifacts
