---
id: 318
title: Optimize Nevaarize and Supremacy for high-concurrency low-RAM efficiency (Tier 1 cache, Tier 2 append-only ledger, Tier 3 HTTP slab + budget math)
type: perf
status: in_progress
goal: high-concurrency-low-ram-optimization
created_at: 2026-12-29T02:43:00Z
---

# Task 318: High-Concurrency Low-RAM Optimization (Goal)

- [ ] Tier 1: Eliminate per-request JSON disk read/re-parse waste in Supremacy WMS (`computeSummary`, `/api/summary`, `/api/items`, `/api/movements`, HTML views) via cached snapshots with versioned invalidation.
- [ ] Tier 2: Replace O(n) full-file rewrite for `POST /movements` with O(1) append-only NDJSON ledger (`movements.ndjson`) while keeping `allMovements()` / API / UI fully compatible.
- [ ] Tier 3: Inspect available C++26 toolchain, refactor `core/stdlib/src/http*` idle connection storage from `unordered_map<fd, shared_ptr>` + eager `reserve(256)` to flat `fd`-indexed pool + lazy request buffer allocation, and refine `core/src/resource_budget.cpp` `connectionsSmart` formula to match true per-connection RAM footprint (no hardcoded limits).
- [ ] Verify: Rebuild `bin/nevaarize`, run `runSupremacyTests.nva`, True AOT `install.sh`, and re-run 1 GB-capped benchmark comparing Before vs After (RPS, latency, high-socket count, O(1) sustained writes, RSS plateau).
- [ ] Restart live preview daemons (`19999`, `20000`), commit atomically, and push to `devv` and `main`.
