---
id: 278
title: G012 Phase 5-6 - Real claw HTML parser/selector, ai RandU (SYS_getrandom), ai Softmax, and harness logEvent
type: feature
status: done
goal: G012
created_at: 2026-12-28T04:39:00+00:00
---

# Task 278: G012 Phase 5-6 (Real claw + ai + harness logEvent)

- [x] Add freestanding `aiRandU` (`SYS_getrandom`), `aiSoftmax` (numerically stable SSE2 + x87 `exp`), `clawCrawlFile` (`fileRead` + HTML `<tag>text</tag>` parser), and `clawSelect` (tag matcher) stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `ai.RandU`, `ai.Softmax`, `claw.CrawlFile`, `claw.Select` in `core/src/aot_compiler.cpp`.
- [x] Add test #38 (`ai_softmax_randu_and_claw_html`) to `tests/aot/runAotTests.nva` (`38/38` PASS), build & verify in Docker (`make release` 0 warnings, `AOT 38/38`, `regressions 6/6`, `typed 73/73`, `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`), commit & push `devv` + `main`.
