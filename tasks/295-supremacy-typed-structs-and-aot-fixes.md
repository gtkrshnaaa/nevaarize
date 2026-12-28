---
id: 295
title: Convert Supremacy core contracts to typed structs and fix 4 generic AOT compiler bugs for 100% JIT==AOT parity
type: fix
status: done
goal: null
created_at: 2026-12-28T13:01:13+00:00
---

# Task 295: Supremacy Typed Structs and Generic AOT Parity Fixes

- [x] Fix `typeExprElemKind` missing `TypeKind::MAP` value element kind in `core/src/aot_compiler.cpp`.
- [x] Add `rewriteTypeExpr` in `rewriteModuleRefs` so module-prefixed `struct` types rewrite `declaredType`/`paramTypes` cleanly.
- [x] Track `fieldKinds_` on `STRUCT_DECL` and use `lookupFieldKind` in `exprKind` and `MEMBER_ACCESS` codegen.
- [x] Fix `str(bool)` in True AOT to return `"true"` / `"false"` instead of `"1"` / `"0"`.
- [x] Convert Supremacy engine contracts to typed structs (`Response`, `RouteMatch`, `ValidationResult`, `QuerySpec`) and `array<map<string, string>>`.
- [x] Verify `public/main.nva` (`28,765` B), `runSupremacyTests.nva` (`33,875` B, `17/17`), `--verify-jit`, and `tests/aot/runAotTests.nva` (`39/39`) all pass with byte-for-byte `JIT == True AOT` parity.
- [x] Clean up ephemeral Docker image, commit, and push to `devv` and `main`.
