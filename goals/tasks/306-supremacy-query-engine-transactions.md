---
id: 306
title: Add pure .nva query engine (filter, sort, pagination) and atomic multi-op transactions
type: feat
status: done
goal: null
created_at: 2026-12-28T21:49:25Z
---

# Task 306: Pure .nva Query Engine & Atomic Transactions

- [x] Add `products/framework/supremacy/engine/query.nva` with `filterEq`, `filterContains`, `sortBy`, `paginate`, and `queryCollection`.
- [x] Add `products/framework/supremacy/engine/tx.nva` with atomic multi-operation batch transactions (`runAtomicBatch`) and snapshot rollback (`beginSnapshot` / `rollbackSnapshot`).
- [x] Expose `/api/articles/query` in `app/controllers/apiController.nva` and `public/serve.nva`.
- [x] Add unit tests in `tests/runSupremacyTests.nva` covering filtering, sorting, pagination, and atomic rollback on conflict.
- [x] Verify grammar, unit tests, live E2E `/api/articles/query`, commit, and push to `devv` and `main`.
