---
id: 305
title: Refactor Supremacy showcase into real MVC (app/models, app/middleware, app/controllers), add UI Edit Article form, and real sovereign new scaffolder
type: refactor
status: active
goal: null
created_at: 2026-12-28T17:24:53+00:00
---

# Task 305: Real MVC Architecture, Edit UI & Scaffolder

- [x] Add `app/models/article.nva`, `app/models/catalog.nva`, and `app/middleware/requestLog.nva`.
- [x] Add `app/controllers/apiController.nva`, `app/controllers/siteController.nva`, `app/controllers/authController.nva`, and `app/controllers/adminController.nva`.
- [x] Add `Edit` link (`/admin?edit=<slug>`) and prefilled Edit Article form in `views/admin.bone.nva`.
- [x] Slim `public/serve.nva` into a clean route-binding bootstrapper delegating to `app/controllers/*`.
- [x] Upgrade `supremacy sovereign new <app>` to actually create `<app>/{config,public,routes,views}` and write starter files (True AOT compatible).
- [x] Verify `-grammar` (`0 errors`), `runSupremacyTests.nva`, standalone True AOT `install.sh` build + `supremacy sovereign new` test, and live localhost E2E `curl` matrix.
- [x] Commit and push to `devv` and `main`.
