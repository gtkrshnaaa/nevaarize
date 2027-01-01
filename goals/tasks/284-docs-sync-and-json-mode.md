---
id: 284
title: Audit and sync documentation with G011-G014 and add nevaarize docs --json mode
type: feature
status: done
goal: null
created_at: 2026-12-28T09:16:30+00:00
---

# Task 284: Docs Audit, Sync, and JSON Mode

- [x] Add `--json` output mode to `core/src/docs.cpp` (`docs --json`, `docs list --json`, `docs <topic> --json`, `docs module <name> --json`, `docs search <q> --json`, `docs all --json`, JSON error envelopes) and fix hardcoded `(19)` module count to use `detail::modules().size()`.
- [x] Update `core/src/main.cpp` help output to document `docs --json`.
- [x] Sync `README.md` (dual JIT + True AOT ELF64, `20` stdlib modules, `1,628` verified example programs, `docs --json` usage).
- [x] Sync `docs/stdlib/baremetal.md` (`arenaMark`, `arenaReset`, `ioUringSetup`, `ioUringSupported`).
- [x] Build & verify inside Docker (`make release` 0 warnings, `docs 68/68`, `DOCS_JSON_LIST: 20 modules, 13 topics`, `DOCS_JSON_MODULE: ok`, `DOCS_JSON_SEARCH: 18 hits`, `AOT 39/39`, `regressions 6/6`), commit & push `devv` + `main`, clean up Docker image.
