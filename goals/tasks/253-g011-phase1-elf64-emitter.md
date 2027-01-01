---
id: 253
title: G011 - Native Linux x86-64 AOT ELF64 compiler (nevaarize build)
type: feature
status: done
goal: G011
created_at: 2026-12-28T00:08:15+00:00
closed_at: 2026-12-28T00:21:14+00:00
---

# Task 253: G011 Native AOT ELF64 Compiler (`nevaarize build`)

- [x] Phase 1: `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp` emitting valid static Linux x86-64 `ET_EXEC` ELF64 images with freestanding `_start`, `SYS_write`, `SYS_exit`, and signed `int64` formatter.
- [x] Phase 2: `core/include/aot_compiler.hpp` and `core/src/aot_compiler.cpp` compiling pure scalar programs directly to freestanding ELF64 (`~4.4 KB`, `384 KB` RSS) with compile-time optimization, 4x unrolled counted `int_sum`, and exact TRE iterative `fib`.
- [x] Phase 3: Tier 2 standalone `NVB1AOT\0` ELF64 bundler covering 100% of Nevaarize language features and all 20 stdlib modules with FNV-1a checksum and CLI arg forwarding.
- [x] Phase 4: Wired CLI `nevaarize build <input.nva> -o <output>` (plus `-to`, `--aot-pure`, `--aot-bundle`).
- [x] Phase 5: Verified `tests/aot/runAotTests.nva` (`4/4`) and full core regression suites (`regressions 6/6`, `typed 73/73`, `G006 18/18`, `math 5/5`, `baremetal 4/4`, `scripting 5/5`, `docs 68/68`, `performance 4/4`).
- [x] Phase 6: Benchmarked 100M pure static ELF64 (`int_sum_100M`: `4,449 bytes`, `28.45 ms`, `384 KB` RSS; `fib_40`: `4,409 bytes`, `0.32 ms`, `384 KB` RSS).
- [x] Phase 7: Updated `README.md`, closed G011, and committed on `devv`.
