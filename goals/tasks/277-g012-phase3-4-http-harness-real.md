---
id: 277
title: G012 Phase 3-4 - Real harness metrics, structured logging, AF_UNIX sockets, and http Response/Stats
type: feature
status: done
goal: G012
created_at: 2026-12-28T04:34:00+00:00
---

# Task 277: G012 Phase 3-4 (Real harness + http primitives)

- [x] Add real freestanding `harnessMetricAdd`, `harnessMetricRender`, `harnessListenUnix`, `harnessAcceptUnix`, `harnessCloseUnix` (`SYS_socket`/`SYS_bind`/`SYS_listen`/`SYS_accept`/`SYS_close` with `sockaddr_un`), and `httpMakeResponse`/`httpMakeStats` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire all updated `harness` and `http` calls in `core/src/aot_compiler.cpp`.
- [x] Add test #37 (`harness_metrics_and_http_response`) to `tests/aot/runAotTests.nva` (`37/37` PASS), build & verify in Docker (`make release` 0 warnings, `AOT 37/37`, `regressions 6/6`), commit & push `devv` + `main`.
