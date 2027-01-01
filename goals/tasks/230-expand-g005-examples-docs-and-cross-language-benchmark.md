---
id: "230"
title: "Expand G005 typed examples, sync all docs, and benchmark vs rival languages"
type: "feat"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] Expand G005 typed examples, sync all docs, and benchmark vs rival languages

## Description
Expand `examples/typed/` with representative static typed `.nva` programs, synchronize Markdown, HTML, and in-engine terminal docs with G005 static typed syntax and rules, build a cross-language benchmark pitting Nevaarize static typed vs Nevaarize dynamic typed vs strong rival languages (C, C++, Rust, Zig, Go, LuaJIT, Node.js), and diagnose/optimize any case where static typed trails dynamic typed in speed or RSS.

## Acceptance Criteria
- [x] Add 6 representative typed examples under `examples/typed/` (10 total) passing `-grammar`, `fmt --check`, and `--verify-jit`
- [x] Update `README.md`, `docs/mddocs/LANGUAGEREFERENCE.md`, `docs/mddocs/GETTINGSTARTED.md`, `docs/index.html`, `docs/pages/basics.html`, `docs/pages/examples.html`, and `core/src/docs_language.cpp` (`nevaarize docs language` and `nevaarize docs types`)
- [x] Build cross-language typed vs dynamic benchmark harness comparing Nevaarize static typed, Nevaarize dynamic typed, C, C++, Rust, Zig, Go, LuaJIT, and Node.js with checksum parity and RSS tracking
- [x] Optimize engine/JIT so static typed beats dynamic typed on all 3 cross-language workloads (`int_sum` `3.45ms` vs `9.73ms` = `2.82x`, `fib_rec` `40.60ms` vs `55.67ms` = `1.37x`, `struct_dot` `26.13ms` vs `27.10ms`) with identical `2064 KB` RSS
- [x] Pass `typed` (`64/64` + torture `6/6` + overlay `3/3`), `docs` (`68/68` + hygiene `3/3`), `invariants`, `performance` (`4/4`), and `goals` (`5` + `7/7`)

## Verification Evidence
- Cross-language results saved in `benchmarks/typed/latest_results.json`
- Commits: `866debb` (examples), `52e960c` (docs)
