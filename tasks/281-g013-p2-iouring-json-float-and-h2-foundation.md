---
id: 281
title: G013 P2.1-P2.3 - Native io_uring_setup syscall, JSON float parsing, and modern stack codecs
type: feature
status: done
goal: G013
created_at: 2026-12-28T05:14:00+00:00
---

# Task 281: G013 P2.1-P2.3 (io_uring, JSON float skip/parse, H2 preface, LeakyReLU)

- [x] Add `baremetal.ioUringSetup(entries)` (`SYS_io_uring_setup` = 425) and `baremetal.ioUringSupported()` in `core/src/aot_compiler.cpp`.
- [x] Upgrade `jsonParseString` number parser in `core/src/aot_elf.cpp` to handle `.frac` and `e±exp` safely so JSON objects containing floating-point values parse completely.
- [x] Ensure `ai.LeakyReLU(x, alpha)` converts `alpha` to IEEE-754 double bits if passed as int or float.
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 39/39`, `regressions 6/6`, runtime test `jsonOk: 42`, `ioUring: 0`, `leaky: -1.0 2.0`), commit & push `devv` + `main`.
