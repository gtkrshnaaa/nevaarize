---
id: "242"
title: "G007 Phase 3: Lightweight CLI argument parser in system stdlib"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] G007 Phase 3: Lightweight CLI argument parser in system stdlib

## Description
Add `sys.parseArgs(argsArray)` returning a map with `positionals`, `flags`, `help`, and `error`, supporting positional args, `--flag`, `--no-flag`, `--key=value`, `-h`/`--help`, short flag clusters `-abc`, and `--` end-of-options separator with exact parity between JIT and `--eval-oracle`.

## Acceptance Criteria
- [x] Add shared `ParsedCliArgs parseCliArgs(const std::vector<std::string>& args)` helper in `system.hpp` / `system.cpp`
- [x] Wire `sys.parseArgs` into `jit_internal.hpp`, `jit_system_bridge.cpp`, `jit_expr_part07.inc`, and `evaluator_part02.inc`
- [x] Verify JIT and `--eval-oracle` parity inside Docker
