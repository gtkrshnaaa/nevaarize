# Supremacy Checklist

Actionable checklist to move Supremacy from live v0.1 prototype to production-ready self-contained web framework (strictly inside `products/framework/supremacy/`).

## Completed (#1-#9 Verified)

- [x] MVC root surface (`public/`, `routes/`, `app/`, `views/`, `database/`, `config/`, `storage/`) with deep `engine/` core
- [x] Core typed contracts (`Response`, `RouteMatch`, `ValidationResult`, `QuerySpec`, `ViewResult`, `StoreResult`, `ArticleDraft`, `MigrationReport`)
- [x] `.bone.nva` pure `.nva` template engine (`escapeHtml`, `renderVar`, `renderRaw`, `stripComments`, `@if`/`@else`, `@for`, `@section`/`@yield`, `@include`, `compileToNvaFunction`)
- [x] Live HTTP/1.1 server (`public/serve.nva`) serving Kestrel Systems company profile (`/`, `/products`, `/services`, `/blog`, `/blog/:slug`, `/admin`, `/api/*`, `/assets/site.css`)
- [x] Informative HTML/JSON error pages (`404`, `500`, `403`, `409`, `400` traversal guard)
- [x] Atomic JSON collection store (`engine/store.nva`: `loadCollection`, `saveCollection`, `findBySlug`, `slugExists`, `appendItem`, `updateBySlug`, `deleteBySlug`) and form body decoder (`engine/form.nva`)
- [x] Crypto security primitives (`PBKDF2HMACSHA256Hex`, `HMACSHA256Hex` session signing, CSRF token helper) in `engine/security.nva`
- [x] **1. Middleware Pipeline (`http.Use`)**
  - [x] Security headers (`X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, `Referrer-Policy: strict-origin-when-cross-origin`) in `engine/middleware.nva`
  - [x] Structured access logging middleware attached via `srv.Use(server, logMiddleware)`
  - [x] Clean shutdown / signal contract documented (`system.waitSignal` + `http.Stop`)
- [x] **2. Authentication, Sessions & CSRF Enforcement**
  - [x] Env-driven PBKDF2 admin user bootstrap (`SUPREMACY_ADMIN_USER`, `SUPREMACY_ADMIN_PASSWORD`, `SUPREMACY_SESSION_SECRET`; zero plaintext secrets committed)
  - [x] `/login` (`GET`/`POST`) and `/logout` (`POST`) with signed `HttpOnly; SameSite=Lax` cookie sessions (`engine/auth.nva`, `views/login.bone.nva`)
  - [x] Auth guard (`401`) on `/admin` and all `POST /admin/*` routes
  - [x] CSRF verification (`403`) on all `POST /admin/*` and `POST /logout` forms
- [x] **3. Database Migration Runner**
  - [x] `engine/migrate.nva` idempotent migration runner tracking versions in `storage/data/migrations.json`
  - [x] Initial migrations (`001_products`, `002_services`, `003_articles`, `004_users`) run automatically on boot and via `sovereign migrate` / `sovereign migrateStatus`
- [x] **4. Full Admin CMS CRUD**
  - [x] Articles create (`200`), duplicate slug check (`409`), view (`200`), delete (`200` -> `404` after delete)
  - [x] Products create and delete in `/admin`
  - [x] Services create and delete in `/admin`
  - [x] `updateBySlug` primitive implemented in `engine/store.nva`
- [x] **5. `.bone.nva` Template Cache**
  - [x] `engine/cache.nva` caches compiled `.nva` templates into `storage/cache/` keyed by `crypto.SHA256Hex` + `io.WriteFileAtomic`
  - [x] `cacheClear` command wired in `engine/cli/sovereign.nva`
- [x] **6. External AI Provider Integration (Optional Env-Configured)**
  - [x] `engine/ai.nva` checks `AI_API_URL` and `AI_API_KEY` via `stdlib http.Request` with safe fallback to `local-deterministic`
  - [x] Zero API keys or secrets committed
- [x] **7. `sovereign` CLI Generators**
  - [x] `version`, `routes`, `migrate`, `migrateStatus`, `cacheClear`, `makeController`, `makeModel`, `makeView`, `makeMigration`, `serve`, `test`, `help`
- [x] **8. Starter Skeleton Separation**
  - [x] Minimal `skeleton/` (`README.md`, `config/app.nva`, `public/main.nva`) separated from the Kestrel Systems showcase app and verified runnable
- [x] **9. Verification Gate**
  - [x] `nevaarize -grammar`: 25 files analyzed, `0 errors`
  - [x] `tests/runSupremacyTests.nva`: `38/38 ALL_SUPREMACY_TESTS_PASSED`
  - [x] `public/main.nva`: `JIT == True AOT` byte-for-byte parity
  - [x] Live localhost E2E `curl` matrix across public pages, security headers, `401` unauth guard, `302` login + `HttpOnly` cookie, `403` bad CSRF, `409` duplicate slug, full article/product/service CRUD, AI draft automation, template cache creation, and `302` logout
