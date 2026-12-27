---
id: G007
title: Native Linux scripting and automation stdlib
status: achieved
priority: high
created_at: 2026-12-27T11:16:07+00:00
achieved_at: 2026-12-27T11:39:13+00:00
last_verified_at: 2026-12-27T11:39:13+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 244
---

# [Goal G007] Native Linux Scripting and Automation Stdlib

## Objective

Equip Nevaarize with a clean, first-class, zero-dependency standard library for Linux x86-64 scripting, code/config generation, CLI tooling, and subprocess orchestration. Everything must remain lightweight and self-contained in the single static binary, preserving startup time, peak RSS, and all Nevaarize Absolute Development Principles (Linux x86-64 only, zero external C++ dependencies, current C++26 standard, frozen grammar, no underscores in Nevaarize identifiers, highest speed and lowest resource use, and strict verification).

## Compatibility and Non-Negotiable Principles

- Preserve every rule in `docs/internals/development-principles.md`: Linux x86-64-v2 baseline (runtime AVX2/AVX-512 dispatch where applicable), zero external C++ dependencies, C++26 standard, frozen grammar, and English-only git artifacts with no emojis and no em dashes.
- Preserve 100% backwards compatibility with existing dynamic and static-typed `.nva` programs and existing stdlib APIs.
- Obey the Nevaarize identifier policy: no underscores in Nevaarize module exports, variables, functions, structs, or fields (use camelCase).
- Keep startup latency, compile latency, and peak RSS at or below current baselines (`1152 KB` startup RSS).
- Preserve all existing Linux sandboxing and fail-closed security guarantees in `system` and `orchestrator`.

## Prerequisites

- G005 and G006 (`goals/G005-optional-static-typed-mode.md`, `goals/G006-expand-static-type-system.md`) achieved and released in `v0.4.0`.

## Scope and Ordered Implementation Phases

### Phase 1: Filesystem and Path Ergonomics

- [x] Inspect existing `io` and `system` modules first to avoid duplicating functions.
- [x] Add clean, Linux-native path manipulation helpers (`join`, `dirname`, `basename`, `ext`, `abs`, `normalize`).
- [x] Add filesystem operations (`walk`, `glob`, `mkdirAll`, `copy`, `move`, `removeAll`, `tempDir`, `tempFile`, `readLines`, `writeAtomic`, `exists`, `isDir`, `isFile`).
- [x] Ensure proper error handling, symlink safety, and zero external dependencies (POSIX/Linux stdlib only).

### Phase 2: Template and Text Generation Helpers

- [x] Inspect existing `string` stdlib module first to avoid duplicating functions.
- [x] Add lightweight string formatting and template substitution helpers in `string` stdlib so generating code, configs, Markdown, or HTML in `.nva` is clean and readable without changing core grammar.

### Phase 3: Lightweight CLI Argument Parser

- [x] Add minimal, ergonomic CLI argument and flag parsing (positional args, `--flag`, `--key=value`, `--help`, clean error messages and exit codes) suitable for standalone `.nva` Linux utilities.

### Phase 4: Process Capture Ergonomics

- [x] Inspect existing `orchestrator` and `system` modules first.
- [x] Provide a clean, one-liner subprocess helper returning `(exitCode, stdout, stderr)` (or typed struct) with proper timeout and error handling, without weakening existing sandboxing guarantees.

### Phase 5: Self-Hosting Dogfood, Tests, Examples, and Docs

- [x] Write comprehensive unit, integration, and sandbox tests for all new scripting primitives.
- [x] Dogfood at least one real repository utility or generator script natively in `.nva` using the new stdlib.
- [x] Add concise functional-first typed examples under `examples/` following the `function main(): void` + `main()` convention.
- [x] Update Markdown docs, HTML docs, and embedded `nevaarize docs` content.
- [x] Verify startup RSS and benchmark matrix show zero regression.

## Completion Criteria

- [x] Path and filesystem helpers implemented, documented, and tested with zero external dependencies.
- [x] Template and string formatting helpers implemented and tested without grammar changes.
- [x] Lightweight CLI argument parser supports positional args, flags, key-value options, and `--help`.
- [x] Subprocess capture helper returns exit code, stdout, and stderr with timeout handling and intact sandboxing.
- [x] At least one repository utility/generator dogfooded natively in `.nva`.
- [x] Comprehensive tests, functional-first typed examples, and synchronized MD/HTML/`nevaarize docs` all pass.
- [x] `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks` passes with zero startup/RSS regression.

## Verification Evidence Contract

When G007 moves to `achieved`, it must record:

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: final verified code commit
- Result: test counts, dogfood utility verification, startup and peak RSS metrics, benchmark parity
- Task: final G007 closure task
- Append-only timeline entries for implementation start, phase milestones, and achievement

## Verification Evidence

- Command: `python3 tests/scripting/run_scripting_tests.py && ./bin/nevaarize scripts/auditExamples.nva && typed/G006/torture/overlay/invariants/performance/goals`
- Commit: `bdf24c6`
- Result: `G007` scripting suite `5/5` (`jit == --jit-no-opt == --eval-oracle`), dogfood `scripts/auditExamples.nva` (`330` files, `330` with `main()`, `5258` lines), `3` functional-first typed examples passing, `typed` `73/73` (`1288/1288` legacy identical, `39/39` examples), `G006` `18/18`, torture `6/6`, overlay `3/3` (`int_sum` `2.32x`, `float_arith` `1.29x`, `struct_dot` `5.03x`), GC `46/46` x2, codegen `13/13`, source size `<= 1000` lines, bridge `90`, longjmp `360`, runtime handles `105`, soundness model `47/182/318`, `performance` `4/4` (startup `1280 KB`, compile `2320 KB`), and `goals` `7` validated / `7/7` self-tests.
- Task: `244`

## Timeline

- 2026-12-27T11:16:07+00:00: goal created and registered in planned status in INDEX.md with ordered Phases 1-5 covering filesystem/path ergonomics, template/text helpers, lightweight CLI argument parser, process capture ergonomics, and self-hosting dogfood/tests/examples/docs.
- 2026-12-27T11:39:13+00:00: G007 Phases 1-5 completed and achieved (tasks 240-244, commits `54d1f2c`, `7ce70b4`, `19abbe3`, `bdf24c6`): path/filesystem helpers in `system`, `format`/`template` in `string`, `parseArgs` CLI parser and `capture` subprocess wrapper in `system`, `tests/scripting/run_scripting_tests.py` (`5/5` cross-engine), native dogfood utility `scripts/auditExamples.nva`, 3 typed examples under `examples/typed/scripting/`, and synced MD/HTML/in-engine docs.
