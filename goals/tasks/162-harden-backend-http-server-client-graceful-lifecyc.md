---
id: "162"
title: "Harden backend HTTP server/client, graceful lifecycle, and observability stdlib"
type: "hardening"
status: "done"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Harden backend HTTP server/client, graceful lifecycle, and observability stdlib

## Description
Raise Nevaarize backend readiness by hardening the HTTP server and client, adding graceful signal-driven shutdown, structured logging and metrics primitives, bounded operational defaults, and automated backend verification.

## Acceptance Criteria
- [x] HTTP request maps expose case-normalized `headers` and percent-decoded `query` maps in addition to `method`, `path`, and `body`
- [x] `http.Response(status, headers, body)` lets handlers set custom status codes, validated response headers, and text or JSON bodies; thrown handler errors produce valid escaped JSON `500` responses
- [x] HTTP server enforces bounded default header/body limits, slow-client read/write deadlines, configurable bind address, and `NEVAARIZE_HTTP_MAX_CONNECTIONS` overload rejection with `503`
- [x] HTTP request parser rejects malformed request lines, conflicting `Content-Length`/`Transfer-Encoding`, duplicate conflicting lengths, invalid header names/values, and unsupported transfer encodings
- [x] HTTP server exposes runtime stats (`http.Stats`) for accepted, active, completed, rejected, parse-error, byte counters, and configured limit values
- [x] Outbound HTTP client supports `http.Request(method, url, headers, body, timeoutMs)` with response headers, chunked response decoding, configurable response size limits, safe URL validation, and explicit errors for unsupported schemes
- [x] Existing `http.Get` and `http.Post` keep working through the new client path with no regressions
- [x] `system.waitSignal(timeoutMs)` provides async-signal-safe SIGINT/SIGTERM/SIGHUP waiting so services can stop HTTP listeners and drain cleanly
- [x] `harness.logEvent(level, message, fields)` emits structured JSON log lines on stderr with log-level filtering and valid escaping
- [x] `harness.metricAdd`, `metricSet`, `metricGet`, `metricRender`, and `metricReset` provide thread-safe integer metrics and deterministic Prometheus text rendering
- [x] Backend test gate covers headers/query, response envelope, chunked client/server, parser rejection cases, limits/timeouts/overload, graceful signal shutdown, logs, metrics, and HTTP stats
- [x] Docs, examples, and `scripts/test.sh verify` updated with backend deployment and security contracts while preserving Linux x86-64, zero external dependencies, and zero syntax design changes

## Verification Evidence
- `./scripts/test.sh verify` exited 0 on Ubuntu 26.04.1 LTS in the resource-capped Docker sandbox (50% free CPU/RAM cap).
- Backend gate: `25/25` checks passed, covering request headers/query, response status/headers/JSON/text, escaped handler errors, chunked requests, six parser rejection cases, `431`/`413` limits, `408` slow-client deadline, `503` overload rejection, chunked client decode, response byte limit, client timeout, graceful SIGTERM drain, structured JSON logs, metrics filtering/render/reset, and HTTP stats.
- Adequacy rate: `100/100`; new `backend-hardening-and-operations` category `25/25` checks (`20/20` weight) alongside semantics `64/64`, resource `5/5`, universality `8/8`, HTTP `5/5`, and regression `8/8`.
- Differential testing: `10000/10000` checked without mismatch in 54.92s.
- Invariants: GC `41/41`, codegen `13/13`, bridge audit `97` allocating entrypoints guarded with no banned legacy/resolver tokens.
- Resolver: `8/8`; failure injection: `10/10` release/stress-GC and `4/4` ASan; adversarial matrix: `16/16`; `--verify-jit` parity passed.
- Full example corpus including new backend example: `1266/1266` under stress-GC (`12.99s`), ASan/LSan (`24.23s`), UBSan (`8.65s`), and release runner.
- Valgrind torture fixture `ERROR SUMMARY: 0 errors from 0 contexts`; TSan async suites passed with no reports; seeded frontend/JIT/JSON fuzz gates passed.
- `./scripts/test.sh adequacy` exited 0 with `Adequacy rate: 100/100`; `./scripts/test.sh backend` exited 0 with `[PASS] backend gate: 25/25 checks passed`.

## Context / Notes
- Zero external dependencies and zero parser/lexer/AST syntax changes.
- New stdlib files: `core/stdlib/include/http_client.hpp`, `core/stdlib/src/http_client.cpp`; backend tests under `tests/backend/`; deployment contract in `docs/internals/backend-guide.md`; example in `examples/backend/resilientService.nva`.
- TLS is intentionally kept at an audited reverse proxy boundary; `https://` URLs return an explicit error from the built-in zero-dependency client.
