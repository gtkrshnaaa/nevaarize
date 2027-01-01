---
id: 321
title: Add stdlib websocket as a thin, zero-duplication public surface over existing WebSocket implementation (preserving http.Ws* compatibility)
type: feat
status: done
goal: null
created_at: 2026-12-29T04:34:00Z
---

# Task 321: Add stdlib websocket Module

- [x] Registered `websocket` module and methods (`client`, `connect`, `listen`, `accept`, `send`, `sendBinary`, `recv`, `ping`, `close`, `closeHandle`, `lastOpcode`, `lastError`) in `core/src/grammar_registry.cpp`.
- [x] Dispatched `websocket.*` directly to existing `jit_http_ws_*` functions in `core/src/jit/jit_expr_part08.inc` (zero C++ duplication, keeps `http.Ws*` intact).
- [x] Added `websocket` dispatch to `core/src/evaluator_part01.inc` and `core/src/evaluator_part03.inc` for interpreter parity.
- [x] Rebuilt `bin/nevaarize` (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`).
- [x] Verified end-to-end `import stdlib websocket as ws` server + client echo (`WS_SRV_GOT=hello-nevaarize-ws`, `WS_CLI_REPLY=echo:hello-nevaarize-ws OPCODE=1`, rc `0`).
- [x] Committed (`closes task-321`) and pushed to `devv` and `main`.
