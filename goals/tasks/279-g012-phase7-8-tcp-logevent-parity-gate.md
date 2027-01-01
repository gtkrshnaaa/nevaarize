---
id: 279
title: G012 Phase 7-8 - Real HTTP AF_INET loopback socket, harness.logEvent JSON, and final parity gate
type: feature
status: done
goal: G012
created_at: 2026-12-28T04:43:30+00:00
---

# Task 279: G012 Phase 7-8 (Real HTTP TCP socket, logEvent JSON, final parity gate)

- [x] Add freestanding `httpListenTcp(port)` (`SYS_socket(AF_INET)`, `SYS_setsockopt(SO_REUSEADDR)`, `SYS_bind(127.0.0.1:port)`, `SYS_listen`, `SYS_getsockname` -> real bound port) and `httpStopTcp` (`SYS_close`) stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Add freestanding `harnessLogEvent(level, event, fields)` JSON line emitter using `stubs.jsonMapStringify`.
- [x] Wire `http.ListenAsync`, `http.Stop`, and `harness.logEvent` in `core/src/aot_compiler.cpp`.
- [x] Add test #39 (`http_tcp_loopback_ephemeral`) to `tests/aot/runAotTests.nva` (`39/39` PASS), verify `make release` (0 warnings), `AOT 39/39`, `regressions 6/6`, `typed 73/73`, `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`, update `goals/G012-full-runtime-parity-true-aot.md` & `goals/INDEX.md`, commit & push `devv` + `main`, clean up Docker image.
