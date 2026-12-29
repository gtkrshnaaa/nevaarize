---
id: G014
title: Deepen freestanding AOT kernels (arena reclaim API, ai.GELU, claw inner text extraction)
status: achieved
priority: high
created_at: 2026-12-28T06:11:40+00:00
achieved_at: 2026-12-28T06:29:00+00:00
last_verified_at: 2026-12-28T06:29:00+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 283
---

# [Goal G014] Deepen Freestanding AOT Kernels

## Objective

Continue upgrading Nevaarize's zero-engine static Linux x86-64 ELF64 AOT compiler (`nevaarize build`) with deeper native machine-code kernels while keeping `nevaarize` JIT untouched and obeying all Absolute Development Principles (Linux x86-64-v2, C++26, zero external deps, zero libc in AOT, frozen grammar, no underscores in Nevaarize identifiers).

## Ordered Scope
- [ ] Expose `baremetal.arenaMark()` / `baremetal.arenaReset(mark)` in AOT so `.nva` loops/handlers can reclaim bump-heap memory in O(1).
- [ ] Add real freestanding `ai.GELU(x)` (`0.5 * x * (1 + tanh(sqrt(2/pi) * (x + 0.044715 * x^3)))` via x87 `exp`).
- [ ] Upgrade `clawCrawlFile` to extract real inner text between `>` and `<` into `el["text"]`.
- [ ] Verify `make release` (0 warnings), `AOT 39/39`, `regressions 6/6`, runtime checks for `arenaMark`/`arenaReset`, `ai.GELU`, and `claw` inner text, commit & push `devv` + `main`.

## Timeline

- 2026-12-28T06:11:40+00:00: goal created and registered in active status in INDEX.md.
- 2026-12-28T06:29:00+00:00: G014 achieved (task 283): exposed `baremetal.arenaMark()` / `baremetal.arenaReset(mark)` with `mark == 0` unmapped-heap guard, added native `ai.GELU(x)` (`x * exp(2u)/(exp(2u)+1)` via x87 `exp`, `0.841191` vs JIT `0.841192`), and upgraded `clawCrawlFile` to extract real HTML inner text (`el["text"]`). Verified `make release` (0 warnings, linkage allowlist PASS), `AOT 39/39`, `regressions 6/6`, `typed 73/73` (`1288/1288` legacy parse identical), `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`, and standalone runtime `arenaReclaimed: 1 1`, `gelu: 0.0 0.841191`, `claw: p hello`.

## Verification Evidence

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: `bada202`
- Result: `make release` (0 warnings, linkage allowlist PASS), `AOT 39/39`, `regressions 6/6`, `typed 73/73` (`1288/1288` legacy parse identical), `G006 18/18`, `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`, and standalone runtime `arenaReclaimed: 1 1`, `gelu: 0.0 0.841191`, `claw: p hello`.
- Task: `283`
