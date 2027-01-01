---
id: 304
title: G015 - Supremacy framework production grade (security, RBAC, throttle, validator, routing, .bone.nva, events/queue/scheduler, reversible migrations, CLI)
type: feat
status: done
goal: G015
created_at: 2026-12-28T17:04:15+00:00
---

# Task 304: G015 Supremacy Framework Production Grade

- [x] Upgrade `engine/security.nva` and `engine/auth.nva` with `crypto.ConstantTimeEqual` and RBAC policy helpers (`hasRole`, `canManageArticles`, `canManageCatalog`).
- [x] Add `engine/throttle.nva` (failed-attempt counter with window tracking for HTTP `429`).
- [x] Add CSP header in `engine/middleware.nva`.
- [x] Add `engine/validator.nva` (declarative rules: `required`, `min`, `max`, `email`, `slug`, `in`).
- [x] Upgrade `engine/router.nva` with `makeNamedRoute`, `groupRoutes`, and `routeUrl`.
- [x] Upgrade `engine/bone.nva` with `@csrf`, `@elseif`, `@empty`, `@for` index, and nested-safe `@if` depth tracking, plus `cacheCount` in `engine/cache.nva`.
- [x] Add `engine/events.nva`, `engine/queue.nva`, and `engine/scheduler.nva` (using `t.millis() / 1000` for full JIT + True AOT parity).
- [x] Upgrade `engine/migrate.nva` with `rollbackLast` and `seedAll`, and wire all new commands into `engine/cli/sovereign.nva` (v0.3.0).
- [x] Wire throttle, validator, update CRUD, events, and queue into `public/serve.nva`.
- [x] Verify `30` files `0 errors`, `46/46` unit tests, `60,867`-byte zero-engine ELF64 via `install.sh`, and full live E2E `curl` matrix.
