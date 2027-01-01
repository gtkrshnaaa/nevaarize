---
id: 293
title: Add agnostic parseCommand and formatHelp CLI helpers to stdlib system
type: feat
status: done
goal: null
created_at: 2026-12-28T12:26:34+00:00
---

# Task 293: Agnostic CLI Command Helpers in Stdlib System

- [x] Add `ParsedCliCommand`, `parseCliCommand`, and `formatCliHelp` in `core/stdlib/include/system.hpp` and `core/stdlib/src/system.cpp`.
- [x] Wire `parseCommand(argsArray, commandSpecs)` and `formatHelp(appName, description, commandSpecs)` into grammar registry, evaluator, JIT bridge (using `jit_map_from_entries_checked`), and embedded docs.
- [x] Add real test coverage in `tests/scripting/run_scripting_tests.py` and dogfood in `products/framework/supremacy/engine/cli/sovereign.nva`.
- [x] Build and verify in ephemeral Docker (`clang++ -std=c++26 -Oz -flto`), run `scripting` (`6/6` 3-way parity) and `docs` (`70/70`), clean up Docker, commit, and push to `devv` and `main`.
