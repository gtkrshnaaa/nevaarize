---
id: 285
title: Add dedicated AOT guide across Markdown, HTML, embedded terminal docs, and sync example counts
type: docs
status: done
goal: null
created_at: 2026-12-28T10:12:30+00:00
---

# Task 285: Dedicated AOT Documentation Guide

- [x] Add `docs/spec/aot.md` covering `nevaarize build` (CLI, ELF64 layout, zero-engine true AOT, diagnostics, supported language & all 20 stdlib modules, `G011`-`G014` freestanding helpers, honest JIT parity notes).
- [x] Add `docs/pages/aot.html` matching the existing docs HTML theme and navigation.
- [x] Sync `docs/mddocs/GETTINGSTARTED.md` (`1,266` -> `1,628`, `10` -> `39`, add AOT link) and `docs/pages/examples.html` (`Ten` -> `39`).
- [x] Add embedded `aot` topic to `core/src/docs_internal.hpp`, `core/src/docs_platform.cpp`, and `core/src/docs.cpp`, and register it in `tests/docs/run_docs_tests.py`.
- [x] Build & verify in Docker (`make release` 0 warnings, `tests/docs/run_docs_tests.py`, `nevaarize docs aot --json`), commit & push `devv` + `main`, clean up Docker image.
