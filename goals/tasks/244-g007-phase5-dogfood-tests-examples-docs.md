---
id: "244"
title: "G007 Phase 5: Dogfood utility, test suite, typed examples, docs, and goal closure"
type: "test"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Test] G007 Phase 5: Dogfood utility, test suite, typed examples, docs, and goal closure

## Description
Add a comprehensive G007 scripting test suite (`tests/scripting/run_scripting_tests.py`), dogfood a real repository generator/audit utility natively in `.nva` (`scripts/auditExamples.nva`), add concise functional-first typed examples under `examples/typed/scripting/`, update embedded `nevaarize docs` (`core/src/docs_modules.cpp`) and Markdown/HTML docs, run full verification, and close `G007`.

## Acceptance Criteria
- [x] Create `tests/scripting/run_scripting_tests.py` testing all Phase 1-4 primitives across JIT, no-opt JIT, and `--eval-oracle` plus timeout/sandbox safety
- [x] Create and run native `.nva` dogfood utility `scripts/auditExamples.nva` using `sys.glob`, `sys.readLines`, `sys.parseArgs`, `str.format`, `str.template`, and `sys.capture`
- [x] Add concise functional-first typed examples under `examples/typed/scripting/` with `function main(): void` + `main()`
- [x] Update `core/src/docs_modules.cpp`, `docs/pages/stdlib.html`, and `docs/mddocs/LANGUAGEREFERENCE.md`
- [x] Pass full verification suites, zero startup/RSS regression, update `goals/G007` and `goals/INDEX.md` to `achieved`, commit on `devv`, and clean up Docker artifacts
