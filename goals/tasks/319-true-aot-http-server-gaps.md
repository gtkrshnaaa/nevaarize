---
id: 319
title: Close real-world True AOT gaps discovered by Supremacy (io.AppendFile, crypto.HexEncode/ConstantTimeEqual, sync mutex, http Response/Listen/Use/Next)
type: feat
status: done
goal: true-aot-http-server-gaps
created_at: 2026-12-29T03:07:30Z
---

# Task 319: True AOT Real-World Gaps (Goal)

- [x] Added `io.AppendFile` / `io.appendFile` (`O_APPEND`) stub and lowering in `core/include/aot_elf.hpp`, `core/src/aot_elf.cpp`, and `core/src/aot_compiler.cpp`.
- [x] Added `crypto.HexEncode` / `crypto.hexEncode` and `crypto.ConstantTimeEqual` / `crypto.constantTimeEqual` pure x86-64 stubs and lowering (unblocks `adminSeeder.nva` in True AOT).
- [x] Added `stdlib sync` (`mutexCreate`, `mutexLock`, `mutexUnlock`, `mutexFree`) pure x86-64 atomic spinlock stubs (`xchg` + `pause`, release store) in True AOT.
- [x] Added `stdlib http` (`Listen`, `Use`, `Next`) lowering + blocking zero-GC arena-reset `httpListenServe` HTTP/1.1 loop in True AOT (handles `200 OK` with `Content-Length` and `404 Not Found`).
- [x] Verified `bin/nevaarize` rebuild (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`), `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh`.
- [x] Verified end-to-end True AOT binaries:
  - `unit.nva` (`crypto.HexEncode`, `crypto.ConstantTimeEqual`, `sync` mutex, `io.AppendFile`): `27,332 bytes` ELF64, exact expected output.
  - `srv.nva` (real zero-engine True AOT HTTP server): `26,533 bytes` ELF64, `3,000/3,000` OK, `1,738.6 RPS` (`p50=4.7ms`, `p95=11.3ms`), **`0.06 MB` RSS / `0.06 MB` HWM** flat!
- [x] Committed and pushed to `devv` and `main`.
