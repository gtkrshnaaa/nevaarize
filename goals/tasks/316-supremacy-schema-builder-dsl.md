---
id: 316
title: Add fluent Schema Builder DSL (engine/schema.nva) with column blueprints, DDL export, and record validation
type: feat
status: done
goal: null
created_at: 2026-12-29T01:36:05Z
---

# Task 316: Supremacy Schema Builder DSL

- [x] Add `engine/schema.nva` with `blueprint`, `id`, `stringCol`, `textCol`, `integerCol`, `boolCol`, `timestamps`, `nullable`, `unique`, `defaultVal`, `toSql`, `dropSql`, and `migration`.
- [x] Upgrade `template/supremacy/database/migrations/schema.nva` and `projects/wms/database/migrations/schema.nva` to use `engine/schema.nva` blueprints.
- [x] Sync `engine/schema.nva` into `projects/wms/engine/` and `projects/kestrel-systems/engine/`.
- [x] Add unit tests for `schema.nva` in `template/supremacy/tests/runSupremacyTests.nva`.
- [x] Verify grammar (`0 errors`), unit tests, standalone True AOT `install.sh` build, commit, and push to `devv` and `main`.
