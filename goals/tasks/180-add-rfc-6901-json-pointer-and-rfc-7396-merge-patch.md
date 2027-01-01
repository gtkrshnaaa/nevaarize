---
id: "180"
title: "Add RFC 6901 JSON Pointer and RFC 7396 Merge Patch to stdlib"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add RFC 6901 JSON Pointer and RFC 7396 Merge Patch to stdlib

## Description
Extend the existing `json` module with RFC 6901 JSON Pointer lookup (`PointerGet`) and RFC 7396 JSON Merge Patch (`MergePatch`) for safe API path resolution and partial document updates without adding a 19th stdlib module or external dependencies.

## Acceptance Criteria
- [x] `json.PointerGet(document, pointer)` implements RFC 6901 resolution for empty pointers, object keys, array indexes, `~0`/`~1` unescaping (including `~01` -> `~1`), rejects malformed pointers, leading-zero or `-` indexes, missing paths, and scalar descent, and records stable byte-offset errors through `LastError` while clearing stale errors on success
- [x] `json.MergePatch(target, patch)` implements RFC 7396 recursive object merge, null key removal, scalar/array replacement, non-object target behavior, non-mutating result creation, catchable runtime errors for non-string patch keys or depth overflow, and respects `NEVAARIZE_JSON_MAX_DEPTH`
- [x] Grammar registry, evaluator dispatch, JIT typed bridge (`JITValueResult` dynamic typing), embedded module summary, terminal docs, canonical `docs/stdlib/json.md`, root stdlib tables, and validator fixture expose both methods
- [x] `tests/stdlib/jsonPatch.nva` verifies RFC 6901 vectors, access errors, RFC 7396 Appendix A vectors, input immutability, wrong-type pointer rejection, non-string patch key rejection, and depth limit behavior across JIT, no-opt JIT, and evaluator modes
- [x] `tests/stdlib/run_stdlib_expansion_tests.py` runs the new fixture and docs checks; stdlib expansion gate count updates from `9/9` to `10/10` across README, internals plan, and embedded docs
- [x] Targeted suites, language hygiene, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `core/stdlib/src/json_pointer.cpp` implements RFC 6901 token resolution with single-pass `~1`/`~0` decoding, canonical array index validation, and `LastError` messages carrying pointer byte offsets. `core/stdlib/src/json_merge_patch.cpp` implements recursive RFC 7396 merging with null member deletion, cloned containers, cycle detection, depth limits, and catchable errors for non-string patch keys.
- `core/src/jit/jit_stdlib_bridge.cpp` adds cycle-safe typed conversion for JIT values and dynamic `JITValueResult` bridges; `core/src/jit/jit_expr.cpp` dispatches both methods with `emitNativeCall(..., -1)`; `core/src/evaluator.cpp` wraps stdlib exceptions as catchable `RuntimeError` values and exposes matching behavior across all three execution modes.
- `tests/stdlib/jsonPatch.nva` verifies RFC 6901 vectors (`""`, `/`, `~0`, `~1`, `~01`, percent/caret/pipe/backslash/quote/space keys), array indexes, exact byte-offset error text, all rejected pointer forms including non-string pointers, RFC 7396 Appendix A vectors, non-mutating inputs, non-string patch keys, cyclic containers, and depth overflow under `NEVAARIZE_JSON_MAX_DEPTH=3`.
- Targeted checks: `./scripts/test.sh stdlib` `10/10`; docs `68/68`; validator `42/42`; language hygiene `3/3`; invariant audits `84` guarded entrypoints, `245` raise sites, `105` handle invariants, and `318` soundness invariants.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).
