---
id: "218"
title: "Add DAP debug server, profiler, disassembler, and regex module"
type: "feature"
status: "done"
created_at: "2026-12-25"
updated_at: "2026-12-25"
---

# [Feature] Add DAP debug server, profiler, disassembler, and regex module

## Description
Add a source-level DAP debug server, deterministic JSON profiler, JIT image disassembler, and bounded regex standard library module.

## Acceptance Criteria
- [x] Add `nevaarize dap` with initialize, launch, breakpoints, stackTrace, scopes, bounded variables, next/step, continue, and clean disconnect
- [x] Add evaluator debug hook with source locations, call-stack snapshots, and variable snapshots
- [x] Add `--profile` deterministic JSON schema with mode, wall time, peak RSS, code bytes, and function count
- [x] Add `--dump-asm` deterministic JIT byte rows with source span annotations
- [x] Add bounded `regex` stdlib module with validation, match, full match, find, replace-all, and step-budget failure
- [x] Integrate regex into grammar registry, JIT bridge, evaluator, embedded docs, canonical docs, and module counts
- [x] Add debug tooling and regex tests and wire them into `scripts/test.sh` all, verify, and standalone modes
- [x] Pass debug tooling 15/15, regex 5/5, docs 68/68, and hygiene 3/3

## Verification Evidence
- `./scripts/test.sh debug-tooling` passed `15/15`.
- `./scripts/test.sh regex` passed `5/5`.
- `./scripts/test.sh docs` passed `68/68` and `3/3` hygiene checks.
- Commit: `a5d8c3d`.

## Context / Notes
- Target files: `core/src/dap.cpp`, `core/include/dap.hpp`, evaluator debug hook, JIT profiler/disassembler globals, `core/stdlib/src/regex_engine.cpp`, `core/src/jit/jit_regex_bridge.cpp`, grammar/docs, tooling tests.
- Dependencies: tasks 212 to 217.
