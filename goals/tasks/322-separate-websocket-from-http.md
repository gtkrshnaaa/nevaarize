---
id: 322
title: Remove WebSocket methods from stdlib http so http and websocket are cleanly separated
type: refactor
status: done
goal: null
created_at: 2026-12-29T04:36:00Z
---

# Task 322: Separate stdlib websocket Completely from stdlib http

- [x] Removed all `ws*` methods from `http` in `core/src/grammar_registry.cpp`.
- [x] Removed all `Ws*` dispatch handlers from `moduleName == "http"` in `core/src/jit/jit_expr_part08.inc`.
- [x] Moved WebSocket documentation from `http` into a dedicated `websocket` module entry in `core/src/docs_modules.cpp`.
- [x] Updated `tests/platform/run_transport_tests.py` to use `import stdlib websocket as ws`.
- [x] Rebuilt `bin/nevaarize` (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`).
- [x] Verified `http.WsListen` fails with `Unknown stdlib method 'WsListen' on module 'http'`, `nevaarize docs websocket` renders properly, and both native WebSocket client/server pass Python raw RFC 6455 frame interoperability tests.
- [x] Committed (`closes task-322`) and pushed to `devv` and `main`.
