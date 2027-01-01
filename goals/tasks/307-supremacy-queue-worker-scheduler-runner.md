---
id: 307
title: Add background queue worker loop and persistent cron scheduler runner wired into sovereign CLI
type: feat
status: done
goal: null
created_at: 2026-12-28T21:52:00Z
---

# Task 307: Queue Worker & Cron Scheduler Runner

- [x] Upgrade `products/framework/supremacy/engine/queue.nva` with `claimNextPending`, `processPendingJobs`, `retryFailedJobs`, and `queueStats`.
- [x] Upgrade `products/framework/supremacy/engine/scheduler.nva` with `loadSchedules`, `registerTask`, and `runDueTasks`.
- [x] Wire `queueWork`, `queueRetry`, `scheduleList`, and `scheduleRun` into `engine/cli/sovereign.nva` (True AOT compatible).
- [x] Add unit tests in `tests/runSupremacyTests.nva` covering queue worker processing, retries/failure cap, and scheduler due execution.
- [x] Verify grammar, unit tests, standalone True AOT `install.sh` build, commit, and push to `devv` and `main`.
