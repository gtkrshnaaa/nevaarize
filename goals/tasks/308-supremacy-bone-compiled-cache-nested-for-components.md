---
id: 308
title: Add real compiled .bone.nva cache execution, nested-safe @for loops, and component tags
type: feat
status: done
goal: null
created_at: 2026-12-28T21:55:00Z
---

# Task 308: Compiled .bone.nva Cache Execution, Nested @for & Component Tags

- [x] Upgrade `products/framework/supremacy/engine/bone.nva` with `findMatchingEndFor`, nested-safe `renderFor`, `renderForNested`, `renderComponent`, and `renderComponentSlot` (supporting `<x-name key="val" />` and `<x-name>slot</x-name>`).
- [x] Add `unescapeNvaString` in `bone.nva` and `loadCompiledTemplate` / `extractCompiledBody` in `engine/cache.nva` so cache hits read and execute directly from the compiled `.nva` cache artifact.
- [x] Wire `view.loadCompiledTemplate` in `engine/view.nva` and `app/controllers/shared.nva`.
- [x] Add unit tests in `tests/runSupremacyTests.nva` covering compiled cache hit execution, nested `@for`, and `<x-...>` components with props and slots.
- [x] Verify grammar across all `.nva` files, unit tests, standalone True AOT `install.sh` build, live E2E `curl` matrix, commit, and push to `devv` and `main`.
