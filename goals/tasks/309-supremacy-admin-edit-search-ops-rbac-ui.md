---
id: 309
title: Complete Supremacy admin & blog UX (product/service edit UI, search/pagination UI, ops panel, user/role RBAC UI)
type: feat
status: done
goal: null
created_at: 2026-12-28T22:29:46Z
---

# Task 309: Complete Supremacy Full-Stack UI Gaps (1-4)

- [x] Add Edit forms and update routes for Products (`?editProduct=<slug>`, `POST /admin/products/update`) and Services (`?editService=<slug>`, `POST /admin/services/update`).
- [x] Add search bar and pagination controls on `/blog` and `/admin` articles list using `engine/query.nva`.
- [x] Add Queue, Scheduler & Audit Events monitoring panel + action buttons (`queueWork`, `queueRetry`, `scheduleRun`) in `/admin`.
- [x] Add User & Role management UI (`app/models/user.nva`, `POST /admin/users`, `/admin/users/role`, `/admin/users/delete`) enforcing RBAC policies (`canManageArticles`, `canManageCatalog`, `isAdmin`) while protecting self/last admin.
- [x] Verify grammar across all `.nva` files, unit tests, live E2E `curl` matrix covering items 1-4, commit, and push to `devv` and `main`.
