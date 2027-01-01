---
id: 310
title: Populate database/migrations & seeders, split engine/cli/commands, sync routes, gitignore cache/logs, and atomize views into partials
type: refactor
status: done
goal: null
created_at: 2026-12-28T22:36:58Z
---

# Task 310: Real Tree Hygiene & Atomic Views

- [x] Move migration definitions & seeders out of `engine/migrate.nva` into `database/migrations/schema.nva` and `database/seeders/catalogSeeder.nva`.
- [x] Split `engine/cli/sovereign.nva` command logic into `engine/cli/commands/{info,ops,make}.nva`.
- [x] Sync `routes/web.nva` and `routes/api.nva` with all live routes in `public/serve.nva`.
- [x] Add `products/framework/supremacy/.gitignore`, untrack stale `storage/cache/view*.nva`, and append request logs to `storage/logs/access.log` in `app/middleware/requestLog.nva`.
- [x] Atomize `views/admin.bone.nva` into reusable partials under `views/partials/admin/*.bone.nva` (composed via `@include(...)` in `shared.renderSite`).
- [x] Verify grammar across all `.nva` files, unit tests, standalone True AOT `install.sh` build, live E2E `curl` matrix, commit, and push to `devv` and `main`.
