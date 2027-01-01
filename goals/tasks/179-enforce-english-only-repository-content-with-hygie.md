---
id: "179"
title: "Enforce English-only repository content with hygiene gate"
type: "docs"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Docs] Enforce English-only repository content with hygiene gate

## Description
Remove all non-English natural-language content from the repository and add a deterministic language hygiene gate that scans every project text file for Indonesian prose markers, forbidden em dash characters, and emoji-like code points. Wire the gate into `./scripts/test.sh`, document it, and verify it alongside the existing docs suite.

## Acceptance Criteria
- [x] All non-English comments and prose in tracked project files are rewritten in English (initial audit finds `core/stdlib/src/string.cpp` and `languagebench/bench_cpp.cpp`)
- [x] All em dash characters are removed from authored source comments, diagnostics, examples, and docs using standard hyphens, colons, or punctuation
- [x] `tests/docs/run_language_hygiene.py` scans repository text files deterministically, rejects non-English lexicon matches, em dash characters, and emoji-like code points, and self-tests its detection against temporary fixture files
- [x] `./scripts/test.sh hygiene` runs the gate and `all`, `docs`, and `verify` pipelines include it
- [x] Documentation surfaces (README, internals testing plan, terminal docs where relevant) mention the English-only hygiene gate and its verified count
- [x] Targeted suites and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- Non-English comments in `core/stdlib/src/string.cpp` and `languagebench/bench_cpp.cpp` were rewritten in English; em dash characters were removed from `core/include/grammar.hpp`, `core/src/grammar.cpp`, `core/src/jit/jit_stmt.cpp`, and example headers (`examples/algorithm/*.nva`, `examples/concurrentStress.nva`).
- `tests/docs/run_language_hygiene.py` self-tests detection against temporary fixture files and scans repository text files for non-English lexicon matches, em dash characters, and emoji-like code points while skipping binary/build directories and itself.
- Targeted verification: `./scripts/test.sh hygiene` passed `3/3` checks; `./scripts/test.sh docs` passed docs `68/68` plus language hygiene `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `9/9`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- No UI or runtime behavior changes; grammar diagnostic wording only removes em dash formatting.
- The scanner skips generated binary directories and NUL-containing files; UTF-8 test fixtures remain valid data.
- Initial audit found non-English comments in `core/stdlib/src/string.cpp` and `languagebench/bench_cpp.cpp`; both files are rewritten in English and the scanner enforces the rule going forward.
