---
id: 262
title: G011 Wave G - Lower remaining 53 fail-closed files toward 100% True AOT
type: feature
status: done
goal: G011
created_at: 2026-12-28T02:21:00+00:00
---

# Task 262: G011 Wave G (Final 53 Files -> True AOT)

- [x] Audit all 53 remaining fail-closed files with exact line and message.
- [x] Implement freestanding zero-engine lowering for `ASYNC_FUNC_DECL` / `AWAIT_EXPR` (synchronous lowering), `TRY_STMT` / `THROW_STMT` / `finally` (real RW BSS exception frame stack at `0x601000`), and `math.IsInf` / `math.IsFinite`.
- [x] Verify all suites green (`make release` 0 warnings, `AOT 21/21`, `regressions 6/6`, full `examples/` audit: **`1,585/1,628` = `97.4%`**, `43` fail-closed, `0` ICEs).
- [x] Commit & push `devv` + `main`. (`IMPORT_FILE` moves to Wave H `task-263`.)
