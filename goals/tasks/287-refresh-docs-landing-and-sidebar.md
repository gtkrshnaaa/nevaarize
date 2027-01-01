---
id: 287
title: Refresh docs landing page with AOT/static typing/20-module summary and sync sidebar links
type: docs
status: done
goal: null
created_at: 2026-12-28T10:38:01+00:00
---

# Task 287: Refresh Docs Landing Page and Sidebar

- [x] Rewrite `docs/index.html` metadata, hero, callout, features grid, typed-mode snippet, and AOT CLI block for `v0.6.0` (dual JIT + freestanding ELF64 AOT, opt-in static typing, 20 stdlib modules, 1,628 verified examples, 39/39 AOT parity, `docs --json`).
- [x] Add `AOT Compiler` (`aot.html`) sidebar link across all sibling `docs/pages/*.html` pages.
- [x] Sync stale `19` -> `20` module counts and `1,266` -> `1,628` example counts in `docs/pages/{examples,installation,modules,quickstart,stdlib,testing}.html`.
- [x] Verify zero stale counts remain and run `tests/docs/run_docs_tests.py` + commit & push to `devv` and `main`.
