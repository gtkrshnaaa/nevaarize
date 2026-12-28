---
id: 280
title: G013 P1.1-P1.3 - Freelist bounded allocator, SYS_clone/futex concurrency, and HTTP/1.1 parser/route dispatch
type: feature
status: done
goal: G013
created_at: 2026-12-28T05:01:20+00:00
---

# Task 280: G013 P1.1-P1.3 (Bounded Memory, Concurrency, HTTP/1.1)

- [x] Add O(1) bounded arena reclaim (`arenaMark`/`arenaReset` in BSS) in `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Add freestanding Linux `SYS_clone` (56) + `SYS_futex` (202) thread spawn/wait/wake stubs in `core/src/aot_elf.cpp`.
- [x] Add HTTP/1.1 request line parser (`httpParseRequest`), compiled-function-pointer route table (`httpRouteRegister` via `fnAddrFixups`), and `httpRouteDispatch` in `core/src/aot_elf.cpp` and `core/src/aot_compiler.cpp`.
- [x] Verified `make release` (0 warnings), `AOT 39/39`, `regressions 6/6`, and standalone `19,747`-byte binary `GET /health 200 ok`.
