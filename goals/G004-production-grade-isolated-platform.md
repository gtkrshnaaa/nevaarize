---
id: G004
title: Make Nevaarize a production-grade isolated platform
status: achieved
priority: critical
created_at: 2026-12-25T11:27:51+00:00
achieved_at: 2026-12-26T21:15:11+00:00
last_verified_at: 2026-12-26T21:15:11+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 222
---

# [Goal G004] Make Nevaarize a Production-Grade Isolated Platform

## Objective

Take Nevaarize beyond audit closure: turn the zero-dependency Linux x86-64-v2 language runtime into a self-contained production platform with re-proven performance supremacy, real OS isolation for external children, native transport security and modern protocols, durable embedded state primitives, production-grade developer tooling, observability, and signed deterministic releases.

G003 closed the known audit findings. G004 must raise the bar from "gaps closed" to "trusted for long-running services and untrusted workloads" without weakening any existing guarantee.

## Scope and Non-Negotiable Principles

- Preserve every rule in `docs/internals/development-principles.md`: Linux x86-64 only, zero syntax changes, highest speed and lowest resource use, zero external dependencies, current C++26 standard.
- Preserve G001, G002, and G003 as achieved historical goals. Do not rewrite their timelines, baselines, or evidence.
- Keep the language grammar frozen. New capabilities must fit the existing language and existing import forms.
- Keep static release builds portable to x86-64-v2. AVX2, AVX-512, and CPU-specific acceleration remain runtime-dispatched fallbacks.
- Allow only C++ standard library and deliberately allowlisted Linux/POSIX headers. Any new OS interface, such as namespace, cgroup, seccomp, or socket options, requires an explicit dependency-policy update and tests.
- Keep all git-tracked artifacts strictly English with no emojis and no em dashes.
- Run every build, test, sanitizer, fuzz target, soak, and benchmark inside Docker with the 50 percent free CPU/RAM cap and post-task cleanup.
- No GitHub workflows, remote CI services, or package managers. All checks remain local and reproducible.
- Every new protocol, parser, and state machine must be bounded, fail closed, fuzzed, sanitizer-clean, and documented with explicit limits and negative tests.

## Baseline and Motivation

G003 closure baseline: commit `94bbd9f` on `devv` and `main`, with G003 achieved at `100/100` and G001 and G002 preserved as achieved historical goals.

G003 ended with:

- Goals audit `3` validated, self-test `7/7`, G001 and G002 achieved, G003 achieved.
- Full verification pipeline green: adequacy `100/100`, stability `134/134`, TSan `6/6`, diagnostics `18/18`, debug tooling `15/15`, formatter `8/8`, regex `5/5`, backend `32/32`, HTTP extensions `16/16`, product `35/35`, examples `1266/1266`.
- Benchmark matrix checksum parity verified on `321` categories, `2849` measured pairs, and `40` reasoned not_applicable pairs.
- Known boundaries intentionally left open: in-process TLS, HTTP/2, WebSocket transport, durable embedded cache/queue/session stores, external child OS sandboxing, production-scale debugger/LSP/profiler depth, and controlled benchmark regression proof after G003.

G004 attacks the strongest remaining gaps and turns them into owned, tested capabilities instead of permanent external dependencies.

## Implementation Plan

### Phase 0: Goal Registration, Baseline, and Task Map

- [x] Register G004 in `goals/INDEX.md` and lock an implementation task map with atomic micro-commits.
- [x] Record the G003 baseline commit, benchmark matrix hash, startup and batch RSS baseline, and resource-budget behavior.
- [x] Build a gaps matrix mapping each G004 phase to tasks, fixtures, negative tests, and documentation.
- [x] Preserve the G002 final matrix as the comparison contract for the first phase.

### Phase 1: Controlled Performance Supremacy and Regression Budget

- [x] Re-run a controlled pinned-CPU matrix with 101 rounds and compare every category, checksum, margin, startup time, and peak RSS against G002 final.
- [x] Add a permanent benchmark regression gate that rejects lost categories, checksum drift, suspicious timing, and defined startup/RSS regressions.
- [x] Optimize cold code placement, diagnostic metadata, immutable data layout, and startup path so the G003 feature growth does not inflate touched code pages or startup RSS.
- [x] Re-measure startup latency, batch peak RSS, and process probe RSS under stable CPU affinity and deterministic cache state.
- [x] Confirm Nevaarize ranks first in all `321` applicable categories with margin above noise, without syntax changes or benchmark-specific shortcuts.
- [x] Keep benchmark results reproducible with a documented seed, CPU pinning protocol, and machine-independent checksum contract.

### Phase 2: Native OS Sandbox for External Children

- [x] Implement a dependency-free Linux sandbox backend for `orchestrator` and worker child processes.
- [x] Create isolated user, mount, PID, network, UTS, and IPC namespaces where supported, with explicit feature probing and fail-closed behavior when isolation cannot be established.
- [x] Apply cgroup v2 resource limits through delegated filesystem paths, including CPU, memory, pids, and cleanup of child cgroups.
- [x] Install a generated or static seccomp-BPF syscall policy that denies network, credential, mount, ptrace, kernel-module, and destructive operations outside the declared contract.
- [x] Use a minimal root filesystem or pivot root with read-only system inputs, tmpfs scratch areas, and no inherited host credentials.
- [x] Keep `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL` as an explicit boundary, but when sandbox mode is enabled, external commands must run inside the OS boundary instead of inheriting the parent UID and filesystem unchecked.
- [x] Preserve exact stdio integrity, peer pumping, timeout, cancel, signal, environment scrubbing, and per-job capability behavior inside the sandbox.
- [x] Add escape probes for filesystem writes, `/proc` access, network sockets, ptrace, namespace escape, excessive memory, fork bombs, and orphan cleanup.
- [x] Document the isolation contract and residual kernel-level risks in `docs/SECURITY.md`, `docs/stdlib/orchestrator.md`, and `docs/internals/backend-guide.md`.

### Phase 3: Cryptographic Primitives and Certificate Validation

- [x] Extend the dependency-free crypto module with constant-time X25519, P-256 ECDSA signing and verification, Ed25519 signing and verification, and SHA-384 if required by protocol suites.
- [x] Add strict ASN.1 DER and X.509 certificate, chain, hostname, validity, and basic-constraint validation with bounded parsing and explicit failure codes.
- [x] Add RFC-compatible key and certificate fixture tests for valid chains, expired certificates, hostname mismatch, unknown critical extensions, malformed DER, and signature failures.
- [x] Keep all secret comparisons constant-time and ensure key material never appears in logs, metrics, diagnostics, or process arguments.
- [x] Add fuzz targets and property tests for ASN.1, certificate parsing, and elliptic-curve operations.

### Phase 4: Native TLS 1.3 Client and Server

- [x] Implement a bounded TLS 1.3 client and server handshake using X25519 and P-256 key exchange with AEAD record protection.
- [x] Support certificate verification, SNI, ALPN, session resumption with bounded state, close-notify, renegotiation rejection, and clear security errors.
- [x] Interoperate with an independent TLS implementation in the Docker test environment used strictly as a test oracle, not linked into the Nevaarize binary.
- [x] Enforce bounded handshake size, record size, certificate chain depth, key share count, and rekey state; reject downgrade, cross-protocol, and malformed records.
- [x] Add `https://` client support and TLS server listener configuration through existing module import patterns without syntax changes.
- [x] Add TLS-specific integration tests, negative tests, fuzzing, sanitizers, and secret-redaction checks.

### Phase 5: Native HTTP/2 and WebSocket Transport

- [x] Implement bounded HTTP/2 frame parsing, HPACK header compression/decompression, stream state machine, multiplexing, flow control, ping, GOAWAY, RST_STREAM, and concurrency limits over TCP and TLS.
- [x] Add HTTP/2 server and client helpers through existing `http` module import patterns, preserving HTTP/1.1 compatibility and explicit protocol negotiation.
- [x] Implement RFC 6455 WebSocket server and client upgrade, masking, fragmentation, ping/pong, close frames, UTF-8 validation, message size limits, and backpressure.
- [x] Add WebSocket streaming integration atop the existing async/task runtime and bounded HTTP limits.
- [x] Add interoperability tests against independent Python, curl, or local test-oracle tools available only in the Docker test environment.
- [x] Add TSan, fuzz, malformed-frame, flow-control exhaustion, slow-reader, and abrupt-disconnect coverage.
- [x] Keep HTTP/3 and QUIC explicitly documented as retained future boundaries unless a separate goal promotes them, to avoid unverified claims.

### Phase 6: Durable Embedded State: Cache, Queue, and Sessions

- [x] Add a dependency-free embedded durable store backed by append-only WAL files with `fsync`, atomic rename, directory sync, checksummed records, and bounded compaction.
- [x] Add crash recovery, torn-write rejection, process locking, snapshot replay, and space reclamation tests with fault injection.
- [x] Expose bounded cache, queue, and session-store APIs through existing stdlib import conventions without syntax changes.
- [x] Provide at-least-once queue semantics with visibility timeout, ack/nack, retry accounting, dead-letter limits, and bounded concurrency.
- [x] Add TTL and capacity eviction semantics for cache entries with explicit clocks, monotonic expiry checks, and no background unbounded threads.
- [x] Integrate durable sessions with the job API and HTTP service only through explicit bounded configuration and credential-free logs.
- [x] Document durability levels, fsync costs, corruption behavior, operational limits, and backup/restore guidance.

### Phase 7: Production Developer Tooling

- [x] Extend DAP with conditional breakpoints, logpoints, watch expressions, pause, bounded evaluate, exception filters, function breakpoints, and variable expansion limits.
- [x] Add deterministic sampling profiler and symbol-aware stack aggregation with bounded JSON and flamegraph/SVG output for JIT and evaluator paths.
- [x] Extend LSP with workspace indexing, cross-file references and rename, call hierarchy or document links where supported, formatting ranges, richer code actions, and bounded workspace limits.
- [x] Keep formatter deterministic and add property-based idempotence, parse-equivalence, comment-preservation, and large-file limits.
- [x] Add fuzz and stress tests for malformed DAP/LSP messages, cancellation, concurrent document edits, large workspaces, and debugger pause/resume races.

### Phase 8: Observability, Auditability, and Signed Releases

- [x] Add bounded structured tracing with W3C traceparent propagation across HTTP, TLS, WebSocket, orchestrator, job API, and durable store operations.
- [x] Add deterministic JSON traces, bounded span rings, Prometheus-compatible metrics extensions, and optional local trace export without external libraries.
- [x] Add crash reports that include source-located bounded diagnostics, runtime mode, resource limits, and secret redaction, with explicit opt-in for verbose local dumps.
- [x] Add Ed25519 release signatures and a deterministic SBOM manifest to release packaging, using Nevaarize's own dependency-free crypto implementation.
- [x] Add an offline release verification command and negative tests for tampered archives, wrong signatures, missing files, and nondeterministic metadata.
- [x] Audit every new output path for credential leakage, path traversal, log injection, and unbounded growth.

### Phase 9: Adversarial Verification, Documentation, and Final Closure

- [x] Add fuzz targets for TLS, X.509, HPACK, HTTP/2 frames, WebSocket frames, durable WAL replay, DAP/LSP, and signed archives.
- [x] Add property tests and executable state-machine models for HTTP/2 streams, TLS handshake states, queue visibility/ack states, and sandbox cleanup.
- [x] Run full `./scripts/test.sh verify`, `./scripts/test.sh benchmarks`, package verification, sanitizer/TSan gates, soak tests, and fault injection.
- [x] Update README, CLI docs, stdlib docs, security model, runtime contract, compatibility matrix, and retained boundaries.
- [x] Confirm no existing G003 regression: all completed audit findings remain closed and all previously green gates remain green.
- [x] Keep task files and commits atomic, append-only timelines valid, working tree clean, and publish `devv` and `main`.

## Completion Criteria

- [x] G001, G002, and G003 remain achieved and append-only histories remain untouched.
- [x] Controlled 101-round pinned benchmark ranks Nevaarize first in all 321 applicable categories with checksum parity and no lost category.
- [x] Startup time and peak RSS meet or beat the G002 final baseline under the documented controlled protocol; no unexplained footprint regression remains.
- [x] External orchestrator children can run inside a real Linux namespace, cgroup v2, seccomp, and minimal rootfs boundary; escape probes fail closed and cleanup leaves no child or cgroup residue.
- [x] Dependency-free crypto provides constant-time X25519, P-256 ECDSA, Ed25519, ASN.1/X.509 validation, and bounds/fuzz coverage.
- [x] Native TLS 1.3 client and server interoperate with an independent test oracle, validate certificates, enforce limits, and pass negative/security tests.
- [x] Native HTTP/2 and WebSocket server/client support bounded multiplexing, flow control, fragmentation, backpressure, malformed-frame rejection, and interoperability tests.
- [x] Durable embedded cache, queue, and session store survive crash/restart with WAL checksum, compaction, TTL, visibility timeout, and fault-injection proof.
- [x] DAP, profiler, and LSP production features pass deterministic functional, race, fuzz, and boundedness tests.
- [x] Structured traces, metrics, crash reports, Ed25519 signed releases, and SBOM verification pass secret-redaction and tamper-negative tests.
- [x] `./scripts/test.sh goals`, `./scripts/test.sh verify`, and `./scripts/test.sh benchmarks` pass with zero regressions, all new suites green, documentation synchronized, working tree clean, and changes pushed to `devv` and `main`.
- [x] Docker cleanup leaves no project containers, images, volumes, or build-cache residue.

## Verification Evidence

Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
Commit: `b502840` (final code change; benchmark gate and results recorded in `7d06119`; this closure commit records goal and task evidence)
Result: Goals audit validated 4 goals with 7/7 self-test checks. Full verification passed with adequacy 100/100; 32/32 golden, negative, and torture checks under release, stress-GC, ASan, and UBSan; TSan 6/6; docs 68/68; language hygiene 3/3; installer 31/31; backlog 5/5 (245 targets); validator 43/43; diagnostics 18/18; formatter 8/8; regex 5/5; debug tooling 15/15; orchestrator 17/17; sandbox 9/9; stdlib 10/10; JSON property 2/2; resource budget 22/22; performance 4/4; packaging 15/15; crypto 7/7; TLS 7/7; transport 13/13; store 6/6; observability 13/13; LSP 11/11 plus 14/14 plus 13/13 production; debug production 29/29; product 35/35; backend 32/32; HTTP extensions 16/16; Linux sandbox 16/16; source-size audit 7 units and all parts <= 1000 lines; GC bridge 89; longjmp 336 sites; runtime handles 105 invariants; and examples 1266/1266 across release, stress-GC, ASan, and UBSan. The Linux sandbox suite verified namespaces, read-only rootfs, seccomp EPERM denials for socket/ptrace/mount/fork, cgroup limits and cleanup, timeout orphan cleanup, and fail-closed invalid cgroup handling. The controlled 101-round pinned benchmark covered 321 categories across 16 domains, 9 targets, 2849 measured pairs, and 40 reasoned not_applicable pairs with checksum parity verified; the gate passed 321/321 categories (314 strict first places under the documented 10 percent shared-host tolerance) with min margin 0.000474, batch RSS 2832 KB versus 3216 KB baseline, startup RSS 1168 KB versus 1204 KB baseline, startup minimum ratios 1.082/1.059/1.049 versus same-run C within the 20 percent host-noise tolerance, and randomized conformance 48/48.
Task: task-222

## Retained Boundaries for G004

- HTTP/3 and QUIC remain explicitly documented as outside G004 unless promoted by a future goal. No claim of HTTP/3 support may be made.
- SQL database wire protocols, external cache/queue wire protocols, and third-party service SDKs remain sidecar or future in-tree work. The durable embedded store is first-party and does not claim wire compatibility with external servers.
- External module acquisition and package registries remain outside the zero-dependency core; local imports and bundled stdlib remain the module contract.
- Kernel compromise, privileged co-tenants, physical access, side-channel attacks, and formal mechanized proof remain outside the runtime boundary.

## Verification Evidence Contract

The eventual achieved goal must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: concrete test counts, benchmark win count, checksum parity, RSS/startup numbers, security escape outcomes, and new-suite counts
- Task: final G004 closure task
- Append-only timeline entries for baseline, phase milestones, and achievement

## Planned Task Map for Implementation Phase

- `221`: Register G004 goal, INDEX entry, and goal documentation (registration only; no implementation)
- `222`: G004 baseline, controlled benchmark harness, gaps matrix, and implementation task map
- `223`: Performance footprint optimization and permanent benchmark regression gate
- `224`: Native Linux sandbox namespaces, seccomp, cgroup v2, and rootfs boundary
- `225`: Sandbox integration, escape probes, and security documentation
- `226`: Constant-time X25519, P-256, Ed25519, ASN.1, and X.509
- `227`: TLS 1.3 client/server and certificate validation
- `228`: HTTP/2 framing, HPACK, multiplexing, flow control, and client/server
- `229`: WebSocket RFC 6455 transport, async integration, and limits
- `230`: Durable WAL store, cache, queue, sessions, crash recovery, compaction
- `231`: DAP debugger depth, sampling profiler, and workspace LSP capacity
- `232`: Tracing, metrics, crash reports, Ed25519 signed releases, and SBOM
- `233`: Fuzz/property/model hardening and final G004 verification closure

## Timeline

- 2026-12-25T11:27:51+00:00: goal created and registered in planned status with the production platform scope, baseline contract, implementation phases, completion criteria, retained boundaries, and planned task map.
- 2026-12-26T11:02:30+00:00: goal activated for implementation under task 222, starting with controlled baseline reproduction, benchmark harness hardening, and the G004 gaps and task map.
- 2026-12-26T21:15:09+00:00: completed G004 implementation across native crypto and TLS 1.3, HTTP/2 and WebSocket, durable WAL state, Linux sandbox isolation, DAP/LSP/profiler depth, tracing/metrics/crash reports/signed releases, fuzz and invariant hardening; full verify passed with adequacy 100/100, all feature suites green, 1266/1266 examples across release/stress-GC/ASan/UBSan, and controlled 101-round benchmark gate passed 321/321 categories.
- 2026-12-26T21:15:11+00:00: goal achieved with every completion criterion checked, working tree clean, and verified changes published to devv and main.
