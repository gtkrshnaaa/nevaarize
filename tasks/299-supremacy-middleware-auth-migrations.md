---
id: 299
title: Implement Supremacy v0.2.0 middleware, auth/session/CSRF, migrations, full CRUD, template cache, AI API hook, sovereign CLI generators, and skeleton (#1-#9)
type: feat
status: done
goal: null
created_at: 2026-12-28T14:38:32+00:00
---

# Task 299: Supremacy Production Checklist #1-#9

- [x] #1 Middleware (`engine/middleware.nva`: security headers, `srv.Use` access log).
- [x] #2 Auth, signed `HttpOnly; SameSite=Lax` cookie session, `/login`, `/logout`, CSRF enforcement (`engine/auth.nva`, `views/login.bone.nva`).
- [x] #3 Migration runner (`engine/migrate.nva`, auto-boot + `sovereign migrate`/`migrateStatus`).
- [x] #4 Full Admin CMS CRUD (articles create/dup `409`/delete, products create/delete, services create/delete, `updateBySlug`).
- [x] #5 `.bone.nva` compiled cache (`engine/cache.nva` + `sovereign cacheClear`).
- [x] #6 Optional external AI API (`AI_API_URL`/`AI_API_KEY` via `http.Request` with `local-deterministic` fallback).
- [x] #7 `sovereign` CLI generators (`makeController`, `makeModel`, `makeView`, `makeMigration`, `migrate`, `migrateStatus`, `cacheClear`, `serve`, `test`, `routes`, `version`, `help`).
- [x] #8 Minimal `skeleton/` separated from Kestrel Systems showcase app.
- [x] #9 Full verification: 25 files `0 errors`, `38/38` unit tests, skeleton smoke, `sovereign` CLI, live E2E `curl` Auth/CSRF/CRUD/AI/Cache matrix all green.
