---
id: "007"
title: "Run full Docker verification suites, example compatibility, and sync branches"
type: "test"
status: "in-progress"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Test] Run full Docker verification suites, example compatibility, and sync branches

## Description
Run full Docker verification suites, example compatibility, and sync branches

## Acceptance Criteria
- [x] Fix ASan/LSan runtime compatibility, differential runner oracle edge cases, and parser/lexer fuzz stability
- [x] Support `time` stdlib `Nano`, `micros`, `format`, and fail-loud unknown stdlib method error
- [x] Support scientific notation in lexer and `break`/`continue` in frontend and JIT
- [x] Fix `JITArray` and `JITMap` forwarding on resize so aliased references stay valid
- [x] Scope standalone function `visibleGlobals` to prevent future top-level variables from shadowing locals
- [ ] Tests green in Docker (`scripts/test.sh verify` + 266/266 `examples/runExamples.sh`)
- [ ] Documentation and verification report updated

## Context / Notes
- Target files: 
- Dependencies: None
