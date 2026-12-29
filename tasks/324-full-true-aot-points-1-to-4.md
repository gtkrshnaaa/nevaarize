---
id: 324
title: Complete True AOT WebSocket SHA-1+Base64 dynamic handshake, remaining 4 stdlib modules (21/21), core partial methods, and SO_REUSEPORT scaling
type: feat
status: in_progress
goal: full-true-aot-points-1-to-4
created_at: 2026-12-29T05:03:30Z
---

# Task 324: Full True AOT Points 1 to 4 (Goal)

- [ ] Phase 1: Pure x86-64 `sha1Digest`, `base64Encode`, `base64Decode`, `hexDecode` + dynamic `wsAccept` (`Sec-WebSocket-Key` -> SHA-1 -> Base64) + dynamic `host`/`path` in `wsConnect`. Verify `AOT<->AOT`, `AOT<->JIT`, `JIT<->AOT`, and `AOT<->Python raw RFC 6455`.
- [ ] Phase 2: Add remaining 4 stdlib modules (`buffer`, `regex`, `async`, `orchestrator`) so True AOT reaches `21/21` modules. Verify each with real zero-engine ELF64 tests.
- [ ] Phase 3: Expand high-value partial methods (`string`, `time`, `system`, `sync`, `simd`, `json`, `csv`). Verify each in zero-engine ELF64.
- [ ] Phase 4: Enable `SO_REUSEPORT` on True AOT `httpListenTcp` for multi-process core scaling + verify `runSupremacyTests.nva`, `install.sh`, and final audit report.
- [ ] Commit atomically per phase and push to `devv` and `main`.
