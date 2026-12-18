---
id: "181"
title: "Add deterministic JSON property conformance suite and fuzz hooks"
type: "test"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Test] Add deterministic JSON property conformance suite and fuzz hooks

## Description
Strengthen correctness verification for the JSON RFC extensions and runtime by adding a deterministic property-based conformance suite with independent Python oracles for RFC 6901 `PointerGet` and RFC 7396 `MergePatch`, plus fuzz hooks that exercise pointer resolution and merge patching on arbitrary parsed JSON values.

## Acceptance Criteria
- [x] `tests/stdlib/run_json_property_tests.py` deterministically generates seeded pointer and merge-patch property cases, implements independent Python RFC 6901 and RFC 7396 oracles, and validates results across optimized JIT, no-opt JIT, and evaluator modes
- [x] Property corpus covers root and nested documents, RFC 6901 escaping (`~0`, `~1`, `~01`), empty keys, special characters, array/non-array index errors, missing paths, scalar descent, malformed pointers, null values, all RFC 7396 replacement/removal/merge cases, nested maps, arrays, non-object targets, and input immutability checks
- [x] `tests/stdlib/jsonProperties.nva` driver reads generated cases, reports deterministic per-case results, and is accepted by `-grammar`
- [x] `tests/fuzz/fuzz_json.cpp` calls `jsonPointerGet` and `jsonMergePatch` on parsed fuzz inputs without crashing, leaks, or unchecked recursion
- [x] `scripts/test.sh stdlib`, `all`, and `verify` include the property suite; README, internals testing plan, and embedded terminal docs document the deterministic property coverage and updated verification evidence
- [x] Targeted suites, language hygiene, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `tests/stdlib/run_json_property_tests.py` uses fixed seed `20261218` and independent Python RFC 6901 and RFC 7396 oracles to validate 136 pointer cases and 75 merge-patch cases across optimized JIT, no-opt JIT, and evaluator modes, including special keys, escapes, null values, nested maps/arrays, malformed pointers, error paths, and input immutability.
- `tests/stdlib/jsonProperties.nva` consumes generated cases through staged JSON input and prints deterministic per-case markers; `-grammar` accepts the driver as part of the expanded stdlib fixture set.
- `tests/fuzz/fuzz_json.cpp` now invokes `jsonPointerGet` with arbitrary pointer bytes and `jsonMergePatch` on bounded parsed documents; rebuilt `nevaarize-fuzz-json` completed 23,054 executions in a 3-second smoke run with zero crashes.
- Targeted checks: `./scripts/test.sh stdlib` passed expansion checks `10/10` and JSON property checks `2/2` (`136` pointer cases, `75` merge cases across 3 modes); docs `68/68`; language hygiene `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- The Python oracle is independent of the C++ stdlib implementation and uses only Python stdlib JSON/copy modules.
- The property suite uses a fixed seed so failures remain reproducible and does not introduce external dependencies.
- Language hygiene rules apply to all new comments, docs, and scripts: English only, zero em dashes, zero emoji-like code points.
