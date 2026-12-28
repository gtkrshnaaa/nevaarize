---
id: 276
title: G012 Phase 1-2 - Tagged runtime metadata, recursive json.Stringify, float JSON, and envp
type: feature
status: done
goal: G012
created_at: 2026-12-28T04:22:30+00:00
---

# Task 276: G012 Phase 1-2 (Tagged Runtime, JSON Full, envp)

- [x] Add `envp` capture in `_start` -> RW BSS (`0x602048`) and `sysGetEnv(name)` lookup stub.
- [x] Add recursive `jsonStringify` (handling `STRING`, `INT`, `BOOL`, `FLOAT`, `ARRAY`, `MAP` with key iteration matching JIT spacing).
- [x] Add `json.LastError` BSS slot (`0x602050`) and runtime `json.IsValid` error flag.
- [x] Build & verify in Docker (`make release` 0 warnings, `AOT 36/36`, `regressions 6/6`), commit & push `devv` + `main`.
