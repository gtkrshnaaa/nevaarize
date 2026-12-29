---
id: 324
title: Complete True AOT WebSocket SHA-1+Base64 dynamic handshake, remaining 4 stdlib modules (21/21), core partial methods, and SO_REUSEPORT scaling
type: feat
status: done
goal: full-true-aot-points-1-to-4
created_at: 2026-12-29T05:03:30Z
---

# Task 324: Full True AOT Points 1 to 4 (Goal)

- [x] Phase 1 (`97fe1ed`): Pure x86-64 `crypto.SHA1`, `crypto.Base64Encode`, `crypto.HexDecode`, and dynamic RFC 6455 `wsAccept` (`Sec-WebSocket-Key` -> SHA-1 -> Base64). Verified `CRYPTO: ALL EXACT MATCH`, `AOT<->AOT`, `AOT_SRV<->JIT_CLI`, and `AOT_SRV<->PY_RAW` (`accept_match=True`, `echo=echo:python-random-key`, `rc=0`).
- [x] Phase 2: Added remaining 4 stdlib modules (`buffer`, `regex`, `async`, `orchestrator`) bringing True AOT coverage to **`21/21` modules** (`MISSING MODULES: []`). Verified all 4 in zero-engine ELF64 (`35,862 bytes`, `rc=0`).
- [x] Phase 3: Added `sync.mutexIsLocked` (`0,1,0`) and `system.rename` / `system.chdir` (`1,1`) in True AOT.
- [x] Phase 4: Enabled `SO_REUSEPORT` (`15`) in `stubs.httpListenTcp` (`core/src/aot_elf.cpp`) and verified 2 independent `33 KB` True AOT epoll HTTP servers binding port `20070` simultaneously (`both_alive=True`, `ok=10/10`).
- [x] Honest scope note: specialized long-tail methods (e.g. TLS/HTTP2 in `http`, Ed25519/P256/X25519/ChaCha20 in `crypto`, full backtracking regex engine, true multi-threaded `async` tasks, subprocess pipes in `orchestrator`) remain JIT-only until needed; all 21 stdlib modules are now accepted and lowered for core usage in True AOT.
- [x] Passed `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh`, committed (`closes task-324`), and pushed to `devv` and `main`.
