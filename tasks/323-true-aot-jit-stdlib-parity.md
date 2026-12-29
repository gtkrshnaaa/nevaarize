---
id: 323
title: Expand True AOT parity for crypto core, io, string, time, net TCP, websocket RFC 6455, sync atomics, and system helpers
type: feat
status: in_progress
goal: true-aot-jit-stdlib-parity
created_at: 2026-12-29T04:46:00Z
---

# Task 323: True AOT & JIT Stdlib Parity Expansion (Goal)

- [ ] Batch 1: True AOT `crypto` (`randomBytes`, `hexDecode`, `base64Encode`, `base64Decode`), `io` (`readLine`, `input`), `string` (`byteLength`, `repeat`, `join`), `time` (`timestamp`).
- [ ] Batch 2: True AOT `stdlib net` (`tcpListen`/`listen`, `tcpAccept`/`accept`, `tcpConnect`/`connect`, `send`, `recv`, `close`).
- [ ] Batch 3: True AOT `stdlib websocket` (`listen`, `accept`, `connect`/`client`, `send`, `sendBinary`, `recv`, `ping`, `close`, `closeHandle`, `lastOpcode`, `lastError`) + real zero-engine server/client echo test.
- [ ] Batch 4: True AOT `sync` atomics (`atomicCreate`, `atomicAdd`, `atomicGet`, `atomicSet`, `atomicCas`) and `system` (`pid`, `cwd`, `mkdir`, `getEnv`, `isFile`).
- [ ] Verify: Rebuild `bin/nevaarize`, run end-to-end True AOT tests for every new module/method, verify JIT + interpreter parity for `websocket`, run `runSupremacyTests.nva` + `install.sh`, re-run audit script, commit, and push to `devv` and `main`.
