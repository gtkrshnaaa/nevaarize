---
id: "162"
title: "Harden backend HTTP server/client, graceful lifecycle, and observability stdlib"
type: "hardening"
status: "in-progress"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Hardening] Harden backend HTTP server/client, graceful lifecycle, and observability stdlib

## Description
Raise Nevaarize backend readiness by hardening the HTTP server and client, adding graceful signal-driven shutdown, structured logging and metrics primitives, bounded operational defaults, and automated backend verification.

## Acceptance Criteria
- [ ] HTTP request maps expose case-normalized `headers` and percent-decoded `query` maps in addition to `method`, `path`, and `body`
- [ ] `http.Response(status, headers, body)` lets handlers set custom status codes, validated response headers, and text or JSON bodies; thrown handler errors produce valid escaped JSON `500` responses
- [ ] HTTP server enforces bounded default header/body limits, slow-client read/write deadlines, configurable bind address, and `NEVAARIZE_HTTP_MAX_CONNECTIONS` overload rejection with `503`
- [ ] HTTP request parser rejects malformed request lines, conflicting `Content-Length`/`Transfer-Encoding`, duplicate conflicting lengths, invalid header names/values, and unsupported transfer encodings
- [ ] HTTP server exposes runtime stats (`http.Stats`) for accepted, active, completed, rejected, parse-error, byte counters, and configured limit values
- [ ] Outbound HTTP client supports `http.Request(method, url, headers, body, timeoutMs)` with response headers, chunked response decoding, configurable response size limits, safe URL validation, and explicit errors for unsupported schemes
- [ ] Existing `http.Get` and `http.Post` keep working through the new client path with no regressions
- [ ] `system.waitSignal(timeoutMs)` provides async-signal-safe SIGINT/SIGTERM/SIGHUP waiting so services can stop HTTP listeners and drain cleanly
- [ ] `harness.logEvent(level, message, fields)` emits structured JSON log lines on stderr with log-level filtering and valid escaping
- [ ] `harness.metricAdd`, `metricSet`, `metricGet`, `metricRender`, and `metricReset` provide thread-safe integer metrics and deterministic Prometheus text rendering
- [ ] Backend test gate covers headers/query, response envelope, chunked client/server, parser rejection cases, limits/timeouts/overload, graceful signal shutdown, logs, metrics, and HTTP stats
- [ ] Docs, examples, and `scripts/test.sh verify` updated with backend deployment and security contracts while preserving Linux x86-64, zero external dependencies, and zero syntax design changes

## Context / Notes
- Target files: core/stdlib HTTP/system/harness modules, JIT stdlib bridges, grammar allowlists, tests/backend, docs/stdlib, scripts/test.sh.
- Dependencies: None. No parser/lexer/AST syntax changes.
