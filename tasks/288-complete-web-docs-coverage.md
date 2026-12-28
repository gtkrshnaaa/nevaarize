---
id: 288
title: Audit and expand web docs with dedicated Static Types, Baremetal, upgraded AOT, CLI, and Stdlib coverage
type: docs
status: done
goal: null
created_at: 2026-12-28T10:58:56+00:00
---

# Task 288: Complete Web Docs Coverage

- [x] Add `docs/pages/types.html` covering opt-in static typing (G005/G006), lowercase primitives, generics, structs, `(T1, T2) -> R` callables, boundary semantics, functional-first typed examples, and dual-word value layout.
- [x] Add `docs/pages/baremetal.html` covering `import stdlib baremetal as bm` (virtual memory, W^X protection, typed accessors, CPU/scheduler/clocks/rlimit, eventfd/timerfd/signalfd/epoll, zero-copy sendfile/splice, and freestanding AOT arena/`io_uring` helpers).
- [x] Upgrade `docs/pages/aot.html` to match the full page shell (metadata, full sidebar, typed+AOT code blocks, freestanding module parity matrix, diagnostics, prev/next nav, footer).
- [x] Update `docs/pages/cli.html` (`nevaarize build`, `nevaarize docs --json`) and `docs/pages/stdlib.html` (G009 `math` arsenal description + link to `baremetal.html`).
- [x] Add `Static Types` (`types.html`) and `Baremetal Stdlib` (`baremetal.html`) links to the sidebar in `docs/index.html` and all 20 `docs/pages/*.html`, update `docs/sitemap.xml`.
- [x] Verify with `python3 tests/docs/run_docs_tests.py`, zero broken internal links, zero stray escapes, commit, and push to `devv` and `main`.
