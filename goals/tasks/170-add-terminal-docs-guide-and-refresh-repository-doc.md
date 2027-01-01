---
id: "170"
title: "Add terminal docs guide and refresh repository documentation"
type: "docs"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Docs] Add terminal docs guide and refresh repository documentation

## Description
Add a comprehensive terminal-callable Nevaarize documentation and developer guide (`nevaarize docs` / `nevaarize guide`) covering the CLI, language, types, standard library modules, testing, internals, security, workflow, examples, and troubleshooting, with topic navigation, aliases, search, full manual output, and per-module references. Refresh the repository documentation, including the root README and stale references across docs/spec, docs/stdlib, docs/mddocs, docs/internals, and docs/pages.

## Acceptance Criteria
- [x] `nevaarize docs` and `nevaarize guide` provide topic listing, aliases, topic lookup, search, full-manual output, per-module references, and usage/help with deterministic exit codes and clear unknown-topic diagnostics
- [x] Embedded terminal manual is comprehensive and detailed across overview, getting started, CLI, language, types, stdlib, all 18 stdlib modules, security, environment/resource limits, testing, internals, development workflow, examples, and troubleshooting
- [x] Module references list all 18 stdlib modules including `async` and `orchestrator`, with canonical Markdown file lookup when repository docs are available and embedded fallback summaries
- [x] Deterministic docs CLI tests cover index, list, search, all, every topic, aliases, every module, external doc resolution, unknown topics, help, and embedded-content hygiene; wired into `scripts/test.sh` (`docs`, `all`, `verify`)
- [x] Root README rewritten and refreshed with accurate CLI, language, stdlib, validation, testing, examples, architecture, security, and documentation map; stale claims removed
- [x] `docs/mddocs`, `docs/spec`, `docs/stdlib` (including new `async.md`), `docs/internals`, `docs/index.html`, and `docs/pages` updated for accuracy, current module/test counts, Linux x86-64 target, and terminal docs usage
- [x] Targeted docs tests and full `./scripts/test.sh verify` pass in the resource-capped Docker sandbox; work committed atomically and pushed to `devv` and `main`

## Context / Notes
- Target files: `core/include/docs.hpp`, `core/src/docs.cpp`, `core/src/docs_language.cpp`, `core/src/docs_platform.cpp`, `core/src/docs_modules.cpp`, `core/src/main.cpp`, `tests/docs/`, `scripts/test.sh`, `README.md`, `docs/**`
- Preserve existing syntax, runtime behavior, zero external dependencies, Linux x86-64 target, and all current validation gates.
- All authored content must be English, with zero emojis and zero em dashes. All verification runs inside Docker via `./scripts/test.sh`.
- Final evidence: `tests/docs/run_docs_tests.py` passes `68/68` checks (index, list, aliases, all 13 topics, all 18 modules, canonical docs/stdlib loading, embedded fallbacks, method coverage, search, full manual, help/errors, script-arg safety, repository documentation hygiene); validator `42/42`; orchestrator `17/17`; full `./scripts/test.sh verify` passed with golden/negative/torture across release, stress-GC, ASan/LSan, and UBSan, adequacy `100/100`, engine stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants `84` guarded bridge entrypoints / `239` raise paths / `105` handle checks / soundness model `47` states, `182` transitions, `318` invariants, examples `1266/1266` across release/stress-GC/ASan/UBSan, and Valgrind, resolver, adversarial, fuzz, dependency, and sanitizer build gates green.
