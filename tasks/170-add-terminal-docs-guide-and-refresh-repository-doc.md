---
id: "170"
title: "Add terminal docs guide and refresh repository documentation"
type: "docs"
status: "in-progress"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Docs] Add terminal docs guide and refresh repository documentation

## Description
Add a comprehensive terminal-callable Nevaarize documentation and developer guide (`nevaarize docs` / `nevaarize guide`) covering the CLI, language, types, standard library modules, testing, internals, security, workflow, examples, and troubleshooting, with topic navigation, aliases, search, full manual output, and per-module references. Refresh the repository documentation, including the root README and stale references across docs/spec, docs/stdlib, docs/mddocs, docs/internals, and docs/pages.

## Acceptance Criteria
- [ ] `nevaarize docs` and `nevaarize guide` provide topic listing, aliases, topic lookup, search, full-manual output, per-module references, and usage/help with deterministic exit codes and clear unknown-topic diagnostics
- [ ] Embedded terminal manual is comprehensive and detailed across overview, getting started, CLI, language, types, stdlib, all 18 stdlib modules, security, environment/resource limits, testing, internals, development workflow, examples, and troubleshooting
- [ ] Module references list all 18 stdlib modules including `async` and `orchestrator`, with canonical Markdown file lookup when repository docs are available and embedded fallback summaries
- [ ] Deterministic docs CLI tests cover index, list, search, all, every topic, aliases, every module, external doc resolution, unknown topics, help, and embedded-content hygiene; wired into `scripts/test.sh` (`docs`, `all`, `verify`)
- [ ] Root README rewritten and refreshed with accurate CLI, language, stdlib, validation, testing, examples, architecture, security, and documentation map; stale claims removed
- [ ] `docs/mddocs`, `docs/spec`, `docs/stdlib` (including new `async.md`), `docs/internals`, `docs/index.html`, and `docs/pages` updated for accuracy, current module/test counts, Linux x86-64 target, and terminal docs usage
- [ ] Targeted docs tests and full `./scripts/test.sh verify` pass in the resource-capped Docker sandbox; work committed atomically and pushed to `devv` and `main`

## Context / Notes
- Target files: `core/include/docs.hpp`, `core/src/docs.cpp`, `core/src/docs_language.cpp`, `core/src/docs_platform.cpp`, `core/src/docs_modules.cpp`, `core/src/main.cpp`, `tests/docs/`, `scripts/test.sh`, `README.md`, `docs/**`
- Preserve existing syntax, runtime behavior, zero external dependencies, Linux x86-64 target, and all current validation gates.
- All authored content must be English, with zero emojis and zero em dashes. All verification runs inside Docker via `./scripts/test.sh`.
