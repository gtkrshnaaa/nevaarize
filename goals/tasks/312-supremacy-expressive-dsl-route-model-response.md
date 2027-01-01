---
id: 312
title: Add opinionated Supremacy DSL (routeDsl, resource controllers, response helpers, model helpers) inside engine/
type: feat
status: done
goal: null
created_at: 2026-12-29T00:22:44Z
---

# Task 312: Opinionated Supremacy Engine DSL

- [x] Add `engine/routeDsl.nva` with `get`, `post`, `put`, `patch`, `del`, `named`, `withMiddleware`, `group`, `resource`, and `apiResource`.
- [x] Add `engine/response.nva` with `ok`, `created`, `jsonError`, `html`, `redirect`, and `abort`.
- [x] Add `engine/model.nva` with `all`, `find`, `exists`, `count`, `whereEq`, `search`, `orderBy`, `paginate`, `create`, `update`, `destroy`, and `transaction`.
- [x] Refactor `routes/web.nva` and `routes/api.nva` to use `engine/routeDsl.nva`.
- [x] Document the new DSL in `engine/cli/commands/docsTopics.nva` (`supremacy sovereign docs dsl [--json]`).
- [x] Add unit tests in `tests/runSupremacyTests.nva`, verify grammar, unit tests, True AOT `install.sh` build, commit, and push to `devv` and `main`.
