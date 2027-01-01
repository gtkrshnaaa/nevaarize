---
id: 317
title: Fix concurrent write race condition, pre-warm view cache for cold-start latency, and verify RSS soak stability
type: fix
status: done
goal: null
created_at: 2026-12-29T01:55:00Z
---

# Task 317: Fix Concurrent Write Race, Cold-Start Latency, and Soak Verify

- [x] Added framework-agnostic `engine/lock.nva` wrapping `stdlib sync` mutexes (kept separate from `engine/store.nva` so True AOT CLI binaries stay lean; reverted uncompiled `core/` edits since VPS currently has `g++-13` only).
- [x] Serialized WMS read-modify-write mutations (`createItem`, `updateItem`, `deleteItem`, `createWarehouse`, `deleteWarehouse`, `recordMovement`) with `lock.acquireStore()` / `lock.releaseStore()` and generated unique movement slugs (`mov-<ms>-<newQty>`).
- [x] Synced `engine/lock.nva` across `template/supremacy/`, `projects/kestrel-systems/`, and `projects/wms/`.
- [x] Pre-warmed compiled `.bone.nva` view caches during startup (`warmViews()`) in `projects/wms/public/serve.nva` and `projects/kestrel-systems/public/serve.nva`.
- [x] Verified 1GB-capped (`RLIMIT_AS=1024MB`) concurrent benchmark + 10,000-req soak test: `lost_updates=0` (`10040/10040`), cold-start `p95` dropped `209.1ms -> 10.1ms`, `fds=7` flat, `0` errors across `11,461` requests, RSS plateaued at `53-58 MB` (`VmHWM=59.5MB`).
- [x] Diagnosed soak test harness false alarm: `stdout=subprocess.PIPE` filled Linux 64KB pipe buffer at request ~2,726; switching harness to `DEVNULL` confirmed zero server hang or leak.
- [x] Passed `runSupremacyTests.nva` (`ALL_SUPREMACY_TESTS_PASSED`), True AOT `install.sh` (`111,121` bytes, zero engine), and restarted live daemons on ports `19999` and `20000`.
