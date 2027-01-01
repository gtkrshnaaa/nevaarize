---
id: "186"
title: "Harden LSP file URI local import resolution and document lifecycle tests"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-19"
---

# [Feature] Harden LSP file URI local import resolution and document lifecycle tests

## Description
Make LSP diagnostics resolve local imports from decoded `file://` document URIs instead of analyzing against a synthetic `<lsp>` path, and extend protocol verification to cover local import diagnostics and `didClose` document removal.

## Acceptance Criteria
- [x] `core/src/lsp_diagnostics.cpp` converts `file://` URIs (including `file://localhost` forms and percent-encoded paths) into absolute filesystem paths for `GrammarChecker::analyzeSource`, rejecting non-file, relative, and NUL-containing paths to the existing `<lsp>` fallback
- [x] Opening a document with a local relative import resolves the imported file and publishes empty diagnostics; previously it produced false `semantic.importNotFound` errors
- [x] `tests/lsp/run_lsp_tests.py` adds real framed-stdio checks for local import resolution and for `didClose` publishing empty diagnostics plus clearing the stored document, reaching `11/11`
- [x] README, docs/EDITORS.md, docs/internals/testing-and-hardening-plan.md, and embedded terminal docs update LSP check counts and capabilities
- [x] Targeted LSP, docs, and hygiene suites plus full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `core/src/lsp_diagnostics.cpp` adds `localPathFromUri` with percent-decoding, `file://localhost` host handling, fragment/query trimming, absolute-path validation, and NUL rejection; diagnostics now analyze opened documents against their decoded local path so relative file imports resolve identically to CLI validation. Manual pre-fix reproduction showed false `semantic.importNotFound` and undefined import alias diagnostics; the new test confirms zero diagnostics after the fix.
- `tests/lsp/run_lsp_tests.py` passes `11/11` real framed-stdio checks, including relative local import resolution from a `file://` URI and `didClose` publishing empty diagnostics plus removing the stored document.
- Documentation updated across `README.md`, `docs/EDITORS.md`, `docs/internals/testing-and-hardening-plan.md`, and embedded terminal docs in `core/src/docs_platform.cpp` to `11/11` check counts and the file URI/didClose behavior.
- Targeted checks: `./scripts/test.sh lsp` passed `11/11`; `./scripts/test.sh docs` passed docs `68/68` and language hygiene `3/3`; `python3 tests/docs/run_language_hygiene.py` passed `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, packaging `9/9`, lsp `11/11`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `32/32`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- No protocol capability changes; the server remains dependency-free and uses the existing grammar validator.
- Language hygiene rules apply: English only, zero em dashes, zero emoji-like code points.
