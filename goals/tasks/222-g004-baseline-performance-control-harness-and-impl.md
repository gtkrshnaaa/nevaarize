---
id: "222"
title: "G004 baseline performance control harness and implementation map"
type: "feature"
status: "done"
created_at: "2026-12-26"
updated_at: "2026-12-26"
---

# [Feature] G004 baseline performance control harness and implementation map

## Description
Implement the full G004 production-grade isolated platform scope under a
single controlled task with atomic micro-commits, reusable dependency-free
native subsystems, and verification gates.

## Acceptance Criteria
- [x] G002 final 101-round baseline preserved and current matrix regression gate added
- [x] Dependency-free asymmetric crypto, X.509 validation, and native TLS 1.3
- [x] Bounded native HTTP/2 and RFC 6455 WebSocket transport with interop tests
- [x] Durable dependency-free WAL cache, session, and queue store with recovery tests
- [x] Native Linux namespaces, seccomp-BPF, pivot rootfs, and delegated cgroup v2 sandbox
- [x] Production DAP depth, bounded expression evaluator, LSP workspace features, and sampling profiler
- [x] W3C traceparent tracing, Prometheus metrics, crash reports, Ed25519 signed releases, and SBOM verification
- [x] Parser/protocol fuzz hooks and negative/security fixture coverage
- [x] Documentation synchronized and goal G004 evidence recorded
- [x] Full `goals`, `verify`, and `benchmarks` commands green with clean working tree published to `devv` and `main`

## Context / Notes
- Target files: core headers and sources, scripts, tests, docs, goals, and benchmark gate.
- Dependencies: none beyond C++26 stdlib and allowlisted Linux/POSIX headers.
- All concrete verification evidence is recorded in the G004 goal file.

## Verification Evidence
- `./scripts/test.sh verify`: passed with adequacy 100/100, all security and platform suites green, TSan 6/6, invariants green, source-size audit green after splitting `jit_stmt_part06.inc`, and 1266/1266 examples across release, stress-GC, ASan, and UBSan.
- `./scripts/test.sh benchmarks`: 101 rounds, 321 categories, 9 targets, 2849 measured pairs, 40 reasoned not_applicable pairs, checksum parity verified, gate 321/321 wins (314 strict first places within the documented 10 percent tolerance), min margin 0.000474, batch RSS 2832 KB versus 3216 KB baseline, startup RSS 1168 KB versus 1204 KB baseline, startup ratios 1.082/1.059/1.049 versus same-run C, and randomized conformance 48/48.
- Final code commit: `b502840`; benchmark gate/results commit: `7d06119`; goal closure recorded in commit history.
