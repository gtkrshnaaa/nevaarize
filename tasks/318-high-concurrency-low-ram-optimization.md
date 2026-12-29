---
id: 318
title: Optimize Nevaarize and Supremacy for high-concurrency low-RAM efficiency (Tier 1 cache, Tier 2 append-only ledger, Tier 3 HTTP slab + budget math)
type: perf
status: done
goal: high-concurrency-low-ram-optimization
created_at: 2026-12-29T02:43:00Z
---

# Task 318: High-Concurrency Low-RAM Optimization (Goal)

- [x] Tier 1: Eliminated per-request multi-file JSON read/parse/stringify waste on WMS read endpoints via cached snapshots (`summarySnapshot.json`, `itemsSnapshot.json`, `movementCount.txt`) invalidated on writes.
- [x] Tier 2: Replaced O(n) full-file rewrite for `POST /movements` with O(1) append-only NDJSON ledger (`movements.ndjson`) while keeping `allMovements()` / API / UI fully compatible. Removed redundant fsync calls on rebuildable cache files (`38.3 -> 255.9 RPS`, `lost_updates=0`).
- [x] Tier 3: Installed `clang-19` on VPS, refactored `core/stdlib/include/http.hpp`, `core/stdlib/src/http_part03.inc`, `core/stdlib/src/http_part04.inc` from `unordered_map<int, shared_ptr>` + eager `reserve(256)` to flat `fd`-indexed `idleSlots_` vector + lazy request buffer allocation, and updated `core/src/resource_budget.cpp` (`connectionsSmart = clampSize(usable / (8 * kKiB), 64, 65536)` with no `smartCpu * 256` choke).
- [x] Verified: Rebuilt `bin/nevaarize` (`clang++-19 -std=c++26 -Oz -flto`, `[PASS] dependency policy`), passed `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh` (`111,121` bytes, zero engine), and ran 1 GB-capped benchmark: `2,000/2,000` idle sockets at `~94 bytes/conn` userspace (`0.18 MB` total delta, probe `1.5ms`), `read_api_summary_cached` `2,017.7 RPS`, `read_api_items_cached` `1,830.6 RPS`, `write_movement_ndjson` `255.9 RPS` (`lost_updates=0`), `10,000`-req soak flat at `51.8 MB` RSS / `51.8 MB` HWM (`0` errors).
- [x] Restarted live preview daemons (`19999`, `20000`), verified HTTP `200`, committed, and pushed to `devv` and `main`.
