---
id: 311
title: Add supremacy sovereign docs CLI (human + --json) and split oversized files into semantic folders
type: refactor
status: done
goal: null
created_at: 2026-12-28T22:44:23Z
---

# Task 311: Sovereign Docs CLI & Micro-Atomic Split

- [x] Add `engine/cli/commands/docsTopics.nva` and `engine/cli/commands/docs.nva` supporting `supremacy sovereign docs [topic] [--json]`, wired into `engine/cli/sovereign.nva`.
- [x] Split `engine/bone.nva` into `engine/bone/{escape,control,components,layout}.nva` with a thin facade in `engine/bone.nva`.
- [x] Split `app/controllers/adminController.nva` into `app/controllers/admin/{view,articles,catalog}.nva` and update `public/serve.nva` and `app/controllers/opsController.nva`.
- [x] Verify every production `.nva` file in `products/framework/supremacy/` is concise, grammar check passes (`0 errors`), `runSupremacyTests.nva` passes, standalone True AOT `install.sh` build passes with `supremacy sovereign docs --json`, and live E2E `curl` matrix passes.
- [x] Commit and push to `devv` and `main`.
