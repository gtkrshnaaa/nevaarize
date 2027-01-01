---
id: 255
title: Audit entire examples corpus via nevaarize build and expand functional-first edge-case examples
type: test
status: done
created_at: 2026-12-28T01:01:00+00:00
closed_at: 2026-12-28T01:02:30+00:00
---

# Task 255: Full `nevaarize build` Audit Across `examples/`

- [x] Added 10 functional-first typed edge-case `.nva` examples under `examples/typed/edge/`.
- [x] Audited all `1,628` `.nva` files in `examples/` via `nevaarize build --json-diagnostics` inside Docker (`ubuntu:26.04`).
- [x] Fixed 2 syntax issues in new edge-case files (`03ZeroIterLicmGuard.nva` missing `any` annotations, `06TuplesAndTaggedEnums.nva` tuple return list syntax).
- [x] Result: **`1,628/1,628` build clean** (`150` Tier 1 pure freestanding ELF64 + `1,478` Tier 2 standalone ELF64), **`0` warnings**, **`0` ICEs**, and **`10/10` edge examples executed standalone cleanly**.
