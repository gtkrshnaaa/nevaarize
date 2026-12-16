---
id: "158"
title: "Run fair benchmark against all benchmark languages on latest Ubuntu LTS"
type: "feature"
status: "in-progress"
created_at: "2026-12-16"
updated_at: "2026-12-16"
---

# [Feature] Run fair benchmark against all benchmark languages on latest Ubuntu LTS

## Description
Update the Docker sandbox to the latest Ubuntu LTS, install every benchmark language runtime and toolchain, run a fair same-environment benchmark comparison with optimal compiled-artifact execution, verify whether Nevaarize still leads all five metrics with the lowest peak RAM, and update README and battle report with the newest results.

## Acceptance Criteria
- [ ] Docker base image updated to the latest Ubuntu LTS (26.04)
- [ ] All benchmark languages available in Docker: C++, C, Rust, Zig, Go, Java, Node.js, PHP standard, PHP JIT, Lua 5.4, LuaJIT, Python 3
- [ ] Benchmark runner compiles native artifacts before timing and uses identical resource-monitored execution
- [ ] Complete same-run benchmark executed inside the 50% capped Docker sandbox
- [ ] Nevaarize dominance and peak RAM verified against every benchmark language
- [ ] README benchmark table and battle report updated with newest results and same formatting pattern
- [ ] Sandbox build and verification gates pass on Ubuntu 26.04

## Context / Notes
- Target files: Dockerfile, languagebench/runComparison.sh, languagebench/battle_report.txt, README.md, docs/index.html (benchmark environment notes if needed)
- Dependencies: None for Nevaarize runtime. Docker image adds benchmark-only system toolchains (Java, PHP, Lua, LuaJIT, Zig) and updates Clang runtime package for Ubuntu 26.04.
