---
id: G016
title: Production observability, runtime AOT diagnostics, and real-world insight loop
status: planned
priority: high
created_at: 2026-12-29T05:46:11+00:00
achieved_at: null
last_verified_at: null
verify: "python3 tests/goals/audit_goals.py && ./bin/nevaarize products/framework/supremacy/template/supremacy/tests/runSupremacyTests.nva"
task: null
---

# G016: Production observability, runtime AOT diagnostics, and real-world insight loop

## Context

Compile-time diagnostics in True AOT (`nevaarize build`) already fail closed with structured `BuildDiagnostic` entries, but real production usage revealed concrete observability and diagnostic gaps across True AOT, JIT, and Supremacy:

1. **AOT compile-time location fidelity**: Post-eligibility codegen failures fall back to `line: 0, column: 0`, and errors inside modules flattened by `inlineImportedModules` report the root `inputPath` instead of the originating module path.
2. **AOT runtime crash observability**: Compiled ELF64 binaries lack runtime stack traces, source file/line tables, and signal/crash handlers (`sigaction`/`SIGSEGV`) for post-build failures.
3. **AOT long-tail parity**: Core coverage is 21/21 stdlib modules, while TLS/HTTPS, HTTP/2, modern crypto (`Ed25519`, `P-256`, `X25519`, `ChaCha20-Poly1305`), backtracking regex, OS-thread `task` pool, subprocess pipes in `orchestrator`, and remaining type-annotation / float-op edge cases remain JIT-only.
4. **JIT developer and runtime observability**: Missing built-in request correlation, latency histograms, and structured metrics; local-symbol route delegate boilerplate in userland frameworks.
5. **Supremacy insight loop defects**:
   - `app/middleware/requestLog.nva` performs full `ReadFile` + concat + `WriteFileAtomic` per request (O(N^2) I/O and race risk) without status code, latency (ms), request ID, or structured JSONL format.
   - `engine/errors.nva` concatenates raw strings into JSON error responses without escaping and lacks correlation IDs tied to server logs.
   - Missing `/healthz`, `/readyz`, and `/metrics` endpoints.
   - No automated `nevaarize build` dry-run against Supremacy entrypoints to harvest real `aot.unsupported` gaps.

## Acceptance Criteria

- [ ] Fix True AOT diagnostic source fidelity: preserve originating module path across `inlineImportedModules` and report exact `line`/`column` on codegen failures.
- [ ] Add freestanding runtime fault reporting in True AOT ELF64 binaries (structured stderr error location and crash/signal handler).
- [ ] Fix Supremacy `requestLog.nva` to use append-only structured JSONL (`io.AppendFile`) with timestamp, requestId, method, path, status, latencyMs, and error fields.
- [ ] Fix Supremacy `engine/errors.nva` to JSON-escape all API error fields and emit a matching correlation ID.
- [ ] Add Supremacy `/healthz`, `/readyz`, and `/metrics` endpoints reporting request counts, 4xx/5xx counts, latency summary, RSS, and open fds.
- [ ] Add a repeatable True AOT dry-run probe on Supremacy entrypoints that records structured `aot.unsupported` diagnostics as the backlog for closing remaining JIT-to-AOT gaps.
- [ ] Keep `core/` and `core/stdlib/` 100% framework-agnostic and keep zero product names in Nevaarize language documentation.

## Timeline

- 2026-12-29T05:46:11+00:00: goal created and registered in INDEX.md based on the empirical audit of True AOT, JIT, and Supremacy observability gaps.
