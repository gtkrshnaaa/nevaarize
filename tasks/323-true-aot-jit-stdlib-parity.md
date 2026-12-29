---
id: 323
title: Expand True AOT parity for crypto core, io, string, time, net TCP, websocket RFC 6455, sync atomics, and system helpers
type: feat
status: done
goal: true-aot-jit-stdlib-parity
created_at: 2026-12-29T04:46:00Z
---

# Task 323: True AOT & JIT Stdlib Parity Expansion (Goal)

- [x] Batch 1 (`d22fe4f`): True AOT `crypto.randomBytes`, `io.readLine`/`input`, `string.byteLength`, `time.timestamp` (`CLOCK_REALTIME`).
- [x] Batch 2 (`d22fe4f`): True AOT `stdlib net` TCP sockets (`tcpListen`/`listen`, `tcpAccept`/`accept`, `tcpConnect`/`connect`, `send`, `recv`, `close`). Verified `NET_SRV_GOT=hello-aot-tcp`, `NET_CLI_REPLY=echo:hello-aot-tcp` (`27.5 KB` zero-engine ELF64).
- [x] Batch 3: True AOT `stdlib websocket` (`listen`, `accept`, `connect`/`client`, `send`, `sendBinary`, `recv`, `ping`, `close`, `closeHandle`, `lastOpcode`, `lastError`). Fixed latent `emitHeapConstStr` `disp8` signed overflow bug (>111-byte strings) using `disp32` and fixed `wsSendFrame` `[rsi]` ModRM encoding. Verified `AOT<->AOT` WebSocket echo (`29,713 bytes` zero-engine ELF64, `OP=1`, `rc=0`).
- [x] Batch 4 (`d22fe4f`): True AOT `sync` atomics (`atomicCreate`, `atomicAdd`, `atomicGet`, `atomicSet`, `atomicCas`) and `system` (`pid`, `cwd`, `mkdir`, `getEnv`).
- [x] Coverage moved from `15/21` -> `17/21` modules in True AOT (`async`, `buffer`, `orchestrator`, `regex` remain unlowered; dynamic SHA-1+Base64 `Sec-WebSocket-Accept` needed for arbitrary browser/JIT clients).
- [x] Verified `bin/nevaarize` rebuild (`[PASS] dependency policy`), `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh` (`116,026 bytes`).
- [x] Committed and pushed to `devv` and `main`.
