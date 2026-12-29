---
id: G015
title: Supremacy framework production grade
status: achieved
priority: high
created_at: 2026-12-28T17:04:15+00:00
achieved_at: 2026-12-28T17:08:00+00:00
last_verified_at: 2026-12-28T17:08:00+00:00
verify: "./bin/nevaarize products/framework/supremacy/tests/runSupremacyTests.nva && ./scripts/test.sh goals"
task: null
---

# G015: Supremacy Framework Production Grade

## Objective

Advance the self-contained pure Nevaarize web framework under `products/framework/supremacy/` to a production-grade full-stack architecture with hardened security, declarative validation, named/grouped routing, richer `.bone.nva` templating, event/queue/scheduler primitives, reversible migrations, full CRUD CMS administration, and a standalone zero-engine True AOT `supremacy` CLI binary.

All Supremacy framework code remains strictly inside `products/framework/supremacy/`, keeping Nevaarize core (`core/` and `core/stdlib/`) completely framework-agnostic.

## Ordered Phases

1. **Phase 1 - Hardened Security, RBAC, Policies & Throttling**
   - Constant-time HMAC/CSRF verification via `crypto.ConstantTimeEqual`.
   - Role-based access control (`admin`, `editor`, `viewer`) and authorization policy checks.
   - Login rate-limiting / brute-force throttle (`429 Too Many Requests`).
   - Content-Security-Policy (CSP) header in default security headers.
2. **Phase 2 - Declarative Validation Engine**
   - Rule-based validator (`required`, `min`, `max`, `email`, `slug`, `in`) returning structured per-field error maps.
3. **Phase 3 - Named Routes, Route Groups & Full CMS Update CRUD**
   - Named route registration, prefix grouping, and URL generation (`routeUrl`).
   - Full Create, Read, Update, and Delete handlers for articles, products, and services.
4. **Phase 4 - `.bone.nva` Directives & Cache Telemetry**
   - Add `@elseif`, `@foreach`, `@empty`, `@csrf`, and nested-safe `@if` depth tracking.
   - Track cache hits/misses and expose cache statistics.
5. **Phase 5 - Events, Durable Job Queue & Task Scheduler**
   - Atomic structured audit event log (`engine/events.nva`).
   - Durable job queue with retry counters and status transitions (`engine/queue.nva`).
   - Interval-based task scheduler descriptors and due-check runner (`engine/scheduler.nva`).
6. **Phase 6 - Reversible Migrations & Seeding**
   - Add `rollbackLast` and idempotent `seedAll` to `engine/migrate.nva`.
7. **Phase 7 - Standalone CLI Expansion (`supremacy sovereign`)**
   - Add `new`, `migrateRollback`, `seed`, `queueStatus`, `events`, and `cacheStats`.
   - Verify True AOT build (`nevaarize build`) produces a standalone zero-engine Linux x86-64 ELF64 binary.
8. **Phase 8 - Verification Gate & Live E2E**
   - Expand `tests/runSupremacyTests.nva` covering every module and edge case.
   - Verify `-grammar` (`0 errors`), live localhost E2E `curl` matrix (CSP, `401`, `302`, `403`, `409`, `429`, CRUD Create/Update/Delete, AI draft, events, `404`), standalone `install.sh` build, and zero naming violations.

## Acceptance Criteria

- [x] Constant-time session/CSRF verification, RBAC policies, login throttle, and CSP header implemented and tested.
- [x] Declarative per-field validation engine implemented and wired into CMS endpoints.
- [x] Named routes, route groups, URL generation, and full Article/Product/Service CRUD (incl. Update) verified live.
- [x] `.bone.nva` supports `@elseif`, `@foreach`, `@empty`, `@csrf`, and nested-safe `@if`, plus cache stats.
- [x] `engine/events.nva`, `engine/queue.nva`, and `engine/scheduler.nva` implemented and tested.
- [x] Reversible migrations (`rollbackLast`) and `seedAll` implemented and wired in CLI.
- [x] Standalone zero-engine `supremacy` ELF64 binary builds cleanly via `install.sh` and supports all new commands.
- [x] Full unit test suite, grammar check, live E2E `curl` matrix, and goals check pass cleanly.

## Timeline

- 2026-12-28T17:04:15+00:00: Goal `G015` registered as `active` (task `304`).
- 2026-12-28T17:08:00+00:00: Goal `G015` achieved (`30` files `0 errors`, `46/46 ALL_SUPREMACY_TESTS_PASSED`, `60,867`-byte zero-engine `supremacy` ELF64 binary via `install.sh`, live E2E `curl` matrix green: CSP, `401`, `429` throttle, `302`, `403`, `400`, `409`, Create/Update/Delete, `JOBS_CREATED=YES`, `EVENTS_CREATED=YES`, `404`, `CLEAN_NAMING_OK`).

## Verification Evidence

- Command: `./bin/nevaarize products/framework/supremacy/tests/runSupremacyTests.nva && ./scripts/test.sh goals`
- Commit: `ca9db3b`
- Result: `30` files `0 errors`, `46/46 ALL_SUPREMACY_TESTS_PASSED`, `60,867`-byte zero-engine `supremacy` ELF64 binary via `install.sh`, live E2E `curl` matrix green.
- Task: `304`
