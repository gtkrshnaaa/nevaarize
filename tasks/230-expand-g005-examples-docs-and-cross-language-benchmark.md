---
id: "230"
title: "Expand G005 typed examples, sync all docs, and benchmark vs rival languages"
type: "feat"
status: "in_progress"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Feat] Expand G005 typed examples, sync all docs, and benchmark vs rival languages

## Description
Expand `examples/typed/` with representative static typed `.nva` programs, synchronize Markdown, HTML, and in-engine terminal docs with G005 static typed syntax and rules, build a cross-language benchmark pitting Nevaarize static typed vs Nevaarize dynamic typed vs strong rival languages (C, C++, Rust, Zig, Go, LuaJIT, Node.js), and diagnose/optimize any case where static typed trails dynamic typed in speed or RSS.

## Acceptance Criteria
- [ ] Add 6 representative typed examples under `examples/typed/` (10 total) passing `-grammar`, `fmt --check`, and `--verify-jit`
- [ ] Update `README.md`, `docs/mddocs/LANGUAGEREFERENCE.md`, `docs/mddocs/GETTINGSTARTED.md`, `docs/index.html`, `docs/pages/basics.html`, `docs/pages/functions.html`, `docs/pages/examples.html`, and `core/src/docs_language.cpp` (`nevaarize docs language` and `nevaarize docs types`)
- [ ] Build cross-language typed vs dynamic benchmark harness comparing Nevaarize static typed, Nevaarize dynamic typed, C, C++, Rust, Zig, Go, LuaJIT, and Node.js with checksum parity and RSS tracking
- [ ] Optimize engine/JIT if static typed trails dynamic typed in speed or peak RSS on any benchmarked workload
- [ ] Pass `typed`, `docs`, `hygiene`, `goals`, and benchmark verification cleanly
