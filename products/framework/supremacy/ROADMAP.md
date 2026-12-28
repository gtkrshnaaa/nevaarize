# Supremacy Checklist

Actionable checklist to move Supremacy from live v0.1 prototype to production-ready self-contained web framework (strictly inside `products/framework/supremacy/`).

## Done

- [x] MVC root surface (`public/`, `routes/`, `app/`, `views/`, `database/`, `config/`, `storage/`) with deep `engine/` core
- [x] Core typed contracts (`Response`, `RouteMatch`, `ValidationResult`, `QuerySpec`, `ViewResult`, `StoreResult`, `ArticleDraft`)
- [x] `.bone.nva` pure `.nva` template engine (`escapeHtml`, `renderVar`, `renderRaw`, `stripComments`, `@if`/`@else`, `@for`, `@section`/`@yield`, `@include`, `compileToNvaFunction`)
- [x] Live HTTP/1.1 server (`public/serve.nva`) serving Kestrel Systems company profile (`/`, `/products`, `/services`, `/blog`, `/blog/:slug`, `/admin`, `/api/*`, `/assets/site.css`)
- [x] Informative HTML/JSON error pages (`404`, `500`, `400` traversal guard)
- [x] Atomic JSON collection store (`engine/store.nva`) and form body decoder (`engine/form.nva`)
- [x] Crypto security primitives (`PBKDF2HMACSHA256Hex`, `HMACSHA256Hex` session signing, CSRF token helper) in `engine/security.nva`
- [x] Local deterministic AI article draft generator (`engine/ai.nva`)
- [x] `sovereign` CLI starter (`version`, `routes`, `help`) via `system.parseCommand` and `system.formatHelp`
- [x] Automated unit tests (`tests/runSupremacyTests.nva`, `31/31`) and `JIT == True AOT` parity on `public/main.nva`

## Next Up (Ordered)

- [ ] **1. Middleware Pipeline (`http.Use`)**
  - [ ] Attach security headers middleware (`X-Content-Type-Options`, `X-Frame-Options`, `Referrer-Policy`)
  - [ ] Attach structured request access logging middleware
  - [ ] Add graceful shutdown via `system.waitSignal` + `http.Stop`
- [ ] **2. Authentication, Sessions & CSRF Enforcement**
  - [ ] Add user store (`storage/data/users.json`) seeded with PBKDF2-hashed admin credentials (no plaintext password committed; read bootstrap password from env or generated secret)
  - [ ] Add `/login` (`GET`/`POST`) and `/logout` (`POST`) with signed `HttpOnly; SameSite=Lax` cookie sessions
  - [ ] Protect `/admin` and all `POST /admin/*` routes with session auth guard
  - [ ] Inject and verify CSRF token on every CMS form submission
- [ ] **3. Database Migration Runner**
  - [ ] Add `engine/migrate.nva` tracking applied migration versions in `storage/data/migrations.json`
  - [ ] Add initial idempotent migrations under `database/migrations/` for `products`, `services`, `articles`, and `users`
  - [ ] Wire `migrate` and `migrateStatus` commands into `engine/cli/sovereign.nva`
- [ ] **4. Full Admin CMS CRUD**
  - [ ] Article update (`POST /admin/articles/update`) and delete (`POST /admin/articles/delete`)
  - [ ] Product create, update, delete in `/admin`
  - [ ] Service create, update, delete in `/admin`
  - [ ] Duplicate slug validation and clean flash notice feedback
- [ ] **5. `.bone.nva` Template Cache**
  - [ ] Cache compiled templates into `storage/cache/` keyed by `crypto.SHA256Hex` + `io.WriteFileAtomic`
  - [ ] Add `cacheClear` command to `engine/cli/sovereign.nva`
- [ ] **6. External AI Provider Integration (Optional Env-Configured)**
  - [ ] Support `AI_API_URL` and `AI_API_KEY` via `stdlib http` TLS 1.3 client with timeout and safe fallback to `local-deterministic`
  - [ ] Never commit API keys or secrets
- [ ] **7. `sovereign` CLI Generators**
  - [ ] Add `serve`, `makeController`, `makeModel`, `makeView`, `makeMigration` commands
  - [ ] Add `test` command running `tests/runSupremacyTests.nva`
- [ ] **8. Starter Skeleton & Installer Readiness**
  - [ ] Separate minimal starter template (`skeleton/`) from the Kestrel Systems showcase app
  - [ ] Verify end-to-end fresh scaffold and smoke test inside ephemeral Docker
- [ ] **9. Verification Gate**
  - [ ] Expand `tests/runSupremacyTests.nva` for auth, CSRF, migrations, CRUD, and cache
  - [ ] Live localhost `curl` verification across all public, auth-protected, CRUD, API, and error routes
