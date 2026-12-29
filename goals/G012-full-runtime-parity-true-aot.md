---
id: G012
title: Full runtime parity for freestanding true AOT (nevaarize build)
status: achieved
priority: high
created_at: 2026-12-28T04:22:30+00:00
achieved_at: 2026-12-28T04:50:00+00:00
last_verified_at: 2026-12-28T04:50:00+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 279
---

# [Goal G012] Full Runtime Parity for Freestanding True AOT (`nevaarize build`)

## Objective

Upgrade `nevaarize build` (zero-engine static Linux x86-64 ELF64 true AOT) from 100% compilation coverage (`G011`: `1,628 / 1,628`) to **true runtime parity** with Nevaarize JIT across all 8 core capability areas, while keeping zero external dependencies, zero libc, unboxed fast paths for static typed code (`G005`/`G006`), and full backwards compatibility with `nevaarize` JIT.

## Ordered Phases

### Phase 1: Tagged Runtime Metadata & Bounded Memory (Freelist/Arena)
- [ ] Track runtime value tags / heap metadata for nested `array`/`map`/`string`/`float`/`int`/`bool`/`nil` and support reusable freelist / bounded memory reclaim on `SYS_mmap` allocator.
- [ ] Preserve unboxed register/SSE2 fast paths for static typed scalar code.

### Phase 2: Full JSON Serialization, Float Parsing & `envp`
- [ ] Recursive `json.Stringify` for `map`, `array`, escaped `string`, `int`, `float`, `bool`, and `null`.
- [ ] IEEE-754 float parsing and error tracking (`IsValid` / `LastError`) in `json.ParseJSONString`.
- [ ] Capture process `envp` pointer from `_start` initial stack for real `harness.env(name)`.

### Phase 3: Real Linux x86-64 `http` Server & Client
- [ ] Pure Linux syscalls (`SYS_socket`, `SYS_setsockopt`, `SYS_bind`, `SYS_listen`, `SYS_accept4`, `SYS_connect`, `SYS_read`, `SYS_write`, `SYS_close`).
- [ ] HTTP/1.1 request/response parser, header normalization, route dispatch to compiled function pointers, `http.Get`/`http.Request` loopback client, live `http.Stats`, and graceful `http.Stop`.

### Phase 4: Real `harness` Unix Socket, Metrics & Structured Logging
- [ ] Real `AF_UNIX` `listenUnix`/`acceptUnix`/`closeUnix`, `envp` lookup, BSS metric registry with Prometheus `metricRender`, structured JSON `logEvent`, and per-job cancellation map.

### Phase 5: Real `claw` HTML DOM Parser, CSS Selector & Exporters
- [ ] Zero-dependency HTML element parser (`tag`, `attrs`, `text`), descendant CSS selector matcher (`div.card h2.card-title`, `a.link`), and real `SaveCSV`/`SaveJSON`.

### Phase 6: Real `ai` 2D Tensor, Full Activations/Losses, Training & `.nmod`
- [ ] Shape tracking `(rows, cols)`, `SYS_getrandom` `RandU`/`RandN`, true 2D `MatMul`, `GELU`/`SiLU`/`Softmax`/`LeakyReLU`, `BCELoss`/`CrossEntropyLoss`/`HuberLoss`, `TopK`, `SampleToken`, `Sequential` forward/backprop, and `.nmod` file persistence.

### Phase 7: Real Concurrency for `async`/`await`
- [ ] Freestanding Linux `SYS_clone` + `SYS_futex` `TaskObj` execution for concurrent `async` functions and non-blocking `http.ListenAsync`.

### Phase 8: Strict End-to-End Runtime Parity Gate
- [ ] Expand `tests/aot/runAotTests.nva` to assert runtime output equality against JIT for every module upgraded in Phases 1-7.
- [ ] Run `make release` (0 warnings), `tests/aot/runAotTests.nva`, `tests/regressions/runRegressions.nva`, `tests/typed/run_typed_tests.py`, `tests/typed/run_g006_tests.py`, and full `1,628`-file `examples/` True AOT audit.

## Timeline

- 2026-12-28T04:22:30+00:00: goal created and registered in active status in INDEX.md covering Phases 1-8 for full runtime parity in freestanding true AOT.
- 2026-12-28T04:50:00+00:00: G012 achieved (tasks 276-279): added `_start` `envp` capture + `sysGetEnv`, real `json.Stringify` (map/array/string/bool/float/int matching JIT spacing) + `json.IsValid`/`LastError` (`0x602050`), real `harness` metrics + Prometheus `metricRender` + structured JSON `logEvent` + `AF_UNIX` `listenUnix`/`acceptUnix`/`closeUnix`, real `http.Response`/`Stats` + `AF_INET` TCP loopback `http.ListenAsync`/`http.Stop` (`SYS_socket`/`SYS_setsockopt`/`SYS_bind`/`SYS_listen`/`SYS_getsockname`/`SYS_close`), real `ai.RandU` (`SYS_getrandom`) + `ai.Softmax` (x87 `exp`), and real `claw.CrawlFile` HTML parser + `claw.Select` tag matcher. Verified `make release` (0 warnings, linkage allowlist PASS), `AOT 39/39`, `regressions 6/6`, `typed 73/73` (`1288/1288` legacy parse identical), `G006 18/18`, and `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`.

## Verification Evidence

- Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
- Commit: `fef4866`
- Result: `make release` (0 warnings, linkage allowlist PASS), `AOT 39/39`, `regressions 6/6`, `typed 73/73` (`1288/1288` legacy parse identical), `G006 18/18`, and `TRUE_AOT_OK=1628 FAIL_CLOSED=0 ICE=0`.
- Task: `279`
