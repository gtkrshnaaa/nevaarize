---
id: 294
title: Implement core engine modules for Supremacy framework (http, router, bone, errors, security, orm, kernel) with JIT and AOT verification
type: feat
status: done
goal: null
created_at: 2026-12-28T12:36:14+00:00
---

# Task 294: Supremacy Core Engine v0.1

- [x] Implement `engine/http.nva`, `engine/router.nva`, `engine/bone.nva`, `engine/errors.nva`, `engine/security.nva`, `engine/orm.nva`, and upgrade `engine/kernel.nva`.
- [x] Upgrade `engine/cli/sovereign.nva` with `routes`, `version`, and `help` commands via `sys.parseCommand` / `sys.formatHelp`.
- [x] Expand `tests/runSupremacyTests.nva` (17/17 passing on JIT and `--verify-jit` 3-way parity).
- [x] Fix real diamond/transitive `IMPORT_FILE` prefix bug in `core/src/aot_compiler.cpp` (`visited` map `lexicalNormalize(modPath) -> prefix`, build `localDecls` before recursive inline); verified `39/39` AOT parity suite and `public/main.nva` builds to a 29,424-byte zero-engine ELF64.
- [x] Document follow-up AOT finding: `map<string, string>` lookup prints pointer int unless concatenated with string, and dynamic map/array dispatch in `kernel.dispatch` hits segfault on AOT (next task).
- [x] Commit and push to `devv` and `main`.
