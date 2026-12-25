---
id: "216"
title: "Expand HTTP streaming, Unix listener, routing, cookies, and multipart"
type: "feature"
status: "done"
created_at: "2026-12-25"
updated_at: "2026-12-25"
---

# [Feature] Expand HTTP streaming, Unix listener, routing, cookies, and multipart

## Description
Implement bounded HTTP chunked streaming and SSE, Unix-domain HTTP listener, path parameters, middleware, cookie helpers, multipart parsing, and explicit retained protocol/sidecar boundaries.

## Acceptance Criteria
- [x] Add bounded chunked response streaming with backpressure, write deadline, response-size limit, and client-abort cleanup
- [x] Add SSE event formatting over chunked streaming
- [x] Add Unix-domain HTTP listener with stale socket cleanup and shutdown unlink
- [x] Add path parameter routing populating `req["params"]`
- [x] Add middleware chain with `http.Use` and `http.Next`
- [x] Add strict cookie parse and serialize helpers
- [x] Add bounded multipart/form-data parser
- [x] Document retained HTTP/2, HTTP/3, WebSocket, TLS, database, cache, queue, and session boundaries
- [x] Add `tests/backend/run_http_extensions_tests.py` and wire it into `scripts/test.sh backend`, `all`, and `verify`
- [x] Pass backend 32/32, HTTP extensions 16/16, docs 68/68, and hygiene 3/3

## Verification Evidence
- `./scripts/test.sh backend` passed `32/32` backend checks and `16/16` HTTP extension checks.
- `./scripts/test.sh docs` passed `68/68` docs and `3/3` hygiene checks.
- Commit: `89cd2e5`.

## Context / Notes
- Target files: `core/stdlib/include/http.hpp`, `core/stdlib/src/http.cpp`, `core/stdlib/src/http_extensions.cpp`, `core/src/jit/jit_http_ext_bridge.cpp`, JIT dispatch/bridge, grammar registry, HTTP/backend/security docs, `scripts/test.sh`, `tests/backend/`.
- Dependencies: tasks 212 to 215.
