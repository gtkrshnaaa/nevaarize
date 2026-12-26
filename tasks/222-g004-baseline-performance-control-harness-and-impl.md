---
id: "222"
title: "G004 baseline performance control harness and implementation map"
type: "feature"
status: "in-progress"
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
- [ ] Documentation synchronized and goal G004 evidence recorded
- [ ] Full `goals`, `verify`, and `benchmarks` commands green with clean working tree published to `devv` and `main`

## Context / Notes
- Target files: core headers and sources, scripts, tests, docs, goals, and benchmark gate.
- Dependencies: none beyond C++26 stdlib and allowlisted Linux/POSIX headers.
- All concrete verification evidence is recorded in the G004 goal file.
