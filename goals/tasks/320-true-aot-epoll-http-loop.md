---
id: 320
title: Replace blocking True AOT httpListenServe with non-blocking epoll event loop and flat fd-indexed idleSlots table
type: feat
status: done
goal: null
created_at: 2026-12-29T03:28:30Z
---

# Task 320: True AOT Non-Blocking Epoll HTTP Loop

- [x] Replaced blocking `accept` loop in `stubs.httpListenServe` (`core/src/aot_elf.cpp`) with Linux `epoll_create1` / `epoll_ctl` / `epoll_wait` + `accept4(SOCK_NONBLOCK|SOCK_CLOEXEC)` loop.
- [x] Added flat `fd`-indexed byte table (`idleSlots[65536]` = 1 byte/fd, zero `unordered_map`, zero `shared_ptr`, zero buffer kept when idle).
- [x] Enabled HTTP/1.1 `Connection: keep-alive` with per-request `arenaMark`/`arenaReset` so idle sockets hold 0 request buffer bytes and active RSS stays flat.
- [x] Verified `bin/nevaarize` rebuild (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`), `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh`.
- [x] Benchmarked standalone True AOT epoll ELF64 (`27,020 bytes`, zero engine):
  - `500/500`, `1,000/1,000`, `2,000/2,000`, `4,000/4,000` simultaneous idle sockets: **`delta=0KB` (`60 KB` total RSS)**, probe **`0.8 - 1.3ms`**.
  - `3,000/3,000` HTTP requests: `0` errors, **`60 KB` RSS / `60 KB` HWM** flat!
- [x] Committed (`closes task-320`) and pushed to `devv` and `main`.
