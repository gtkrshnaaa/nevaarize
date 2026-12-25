---
id: G003
title: Close Nevaarize orchestration and platform audit gaps
status: achieved
priority: critical
created_at: 2026-12-25T06:06:05+07:00
achieved_at: 2026-12-25T07:40:00+00:00
last_verified_at: 2026-12-25T07:40:00+00:00
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: 220
---

# [Goal G003] Close Nevaarize Orchestration and Platform Audit Gaps

## Objective

Remediate every finding from the 2026-12-24 Nevaarize audit at revision `eaa5645` so custom harnesses, the durable job API, runtime diagnostics, HTTP services, developer tooling, core source structure, and documentation meet the project's production standards without violating the absolute development principles.

The audit confirmed strong Linux x86-64 process supervision, environment scrubbing, resource bounding, harness workers, and verification depth, but found two high-impact orchestration defects and additional platform gaps. This goal exists so no audit finding is omitted, weakened, or silently converted into an accepted limitation without an explicit decision.

## Scope

- Preserve G001 and G002 as achieved historical goals and never rewrite their evidence or timelines.
- Follow [Absolute Development Principles](../docs/internals/development-principles.md): Linux x86-64 only, no syntax or grammar changes, highest speed and lowest resource use, zero external dependencies, and the current C++ standard.
- Preserve strict sequential IEEE-754 default semantics, fail-closed behavior, monotonic capabilities, static x86-64-v2 release builds, and all existing verification gates.
- Keep all source, tests, documentation, commit messages, and goal entries strictly English with no emojis and no em dashes.
- Run every build, test, sanitizer, fuzzer, benchmark, and probe inside the resource-capped Docker sandbox.
- Fix findings F1 through F8 with concrete code or contract changes, regression tests, and updated documentation.
- Retained architectural boundaries that remain outside this goal must be explicitly documented and covered by negative boundary tests: in-process TLS, HTTP/2, HTTP/3, WebSocket transport, database/cache/queue wire drivers, session persistence stores, and a package manager for external user dependencies. None may be left as accidental or ambiguous gaps.

## Audit Baseline

Audit source commit: `eaa5645` on `devv`.

Audit artifacts: `/root/.opencode/plan/nevaarize-audit/AUDIT_REPORT.md` and `/root/.opencode/plan/nevaarize-audit/probes/`.

Audit method: source review plus a C++26 release binary built inside Docker at `0.9` CPU and `2900 MB` RAM, with `--network none` and `--pids-limit 128` for probes.

### F1 High: Orchestrator child stdio inherits nonblocking mode

- `core/stdlib/src/orchestrator.cpp:296-297` creates stdout and stderr pipes with `O_NONBLOCK` before `fork`, and the child inherits nonblocking write ends through `dup2` at `:312-313`.
- `core/include/console.hpp:34-46` stops writing after any non-`EINTR` error, including `EAGAIN`, without reporting data loss.
- Probe `06_orchestrator_nonblocking_child.nva`: a child running `head -c 1048576 /dev/zero` exits with `HEAD_RC=1`, captures only `8201` bytes, and reports `Resource temporarily unavailable` on stderr.
- Probe `09_orchestrator_nevaarize_child.nva`: a Nevaarize child printing `740000` expected bytes exits with code `0`, records `stdoutBytes: 642895`, `captured: 642895`, `dropped: 0`, and `truncated: 0`, silently losing `97105` bytes.
- The durable job API starts workers through the orchestrator at `core/stdlib/src/job_store.cpp:337-360`, so queued scripts with fast or bursty output can lose bytes below the configured output ceiling.
- Confirmed unaffected paths that must stay intact: `harness.runWorker` captured `740000/740000` bytes in probe `10_harness_worker_writer.nva`; `system.runProcess` captured `1048585` bytes in probe `07_runprocess_nonblocking_child.nva` because it uses blocking pipes and only marks parent read ends nonblocking at `core/stdlib/src/system.cpp:390` and `:457-459`.

### F2 High: Child capability masks do not constrain arbitrary executables

- Probe `01_orchestrator_escape.nva`: a `/bin/sh` job with child capability mask `0` exits with code `0`, reads `/etc/hostname`, writes `/tmp/nevaarize-audit-escape`, and prints `0|escaped`.
- Capability bits are enforced only at Nevaarize runtime boundaries. External executables launched by `orchestrator.create` retain the parent UID and all normal OS permissions; no user, mount, PID, or network namespaces, seccomp filter, or cgroup boundary is created.
- The runtime documentation discloses same-UID execution, but the per-job capability mask wording can be read as a stronger isolation guarantee than exists.
- The durable job API launches `/proc/self/exe`, so submitted scripts remain inside the runtime capability gate.

### F3 High: Concurrent orchestrator jobs can starve on full pipes

- `core/stdlib/src/orchestrator_io.cpp:218-239` pumps only the job passed to `wait`; there is no background pump and no global active-job pump.
- Probe `11_orchestrator_starvation_clean.nva`: while the parent waits up to `5000 ms` on a two-second job B, job A with an `EAGAIN`-aware writer reaches only `8192` bytes and remains `running` at `elapsedMs: 2008`; A completes with all `524293` bytes only after the parent waits on A.
- Custom harnesses that start multiple jobs and wait on one long job can stall other jobs once their pipe buffers fill.

### F4 Medium: Runtime errors lack source locations and call stacks

- Probe `05_diagnostics_stack.nva`: nested division by zero prints only `Unhandled Exception: Division by zero` and `Runtime error: Unhandled Nevaarize exception`, with no file, line, column, or function chain.
- Probe `05b_undefined.nva`: runtime execution prints only `Runtime error: Undefined variable: missingVariable`.
- The static validator is stronger: `-grammar` reports `[L2:C7]` for the same undefined variable.
- Production debugging of nested runtime failures currently requires manual tracing.

### F5 Medium: Backend and protocol surface remains narrow

- HTTP lacks bounded streaming request bodies, incremental chunked or server-sent-events response streaming, and a Unix-domain HTTP listener profile.
- Routing supports exact paths and trailing wildcards only. There are no path parameters, middleware chains, cookie helpers, or bounded multipart parsing.
- In-process TLS, HTTP/2, HTTP/3, WebSocket transport, and database/cache/queue drivers rely on reverse proxies or sidecars.
- Current limits are documented in `docs/internals/testing-and-hardening-plan.md:98-103`, `docs/stdlib/http.md`, `docs/stdlib/crypto.md`, and `docs/SECURITY.md`.

### F6 Medium: Developer tooling remains minimal

- The CLI has no formatter command.
- LSP supports diagnostics, hover, and completion only. It lacks definition, references, rename, workspace and document symbols, signature help, semantic tokens, code actions, and incremental document sync.
- There is no source-level DAP debug server, profiler, or JIT disassembler.
- There is no regex standard library module and no module or package distribution mechanism beyond local files and bundled stdlib.

### F7 Medium: Core implementation files are monolithic

Largest source files at the audited revision:

- `core/src/jit/jit_expr.cpp`: 8,299 lines
- `core/src/jit/jit_stmt.cpp`: 6,951 lines
- `core/src/jit/jit_stdlib_bridge.cpp`: 6,251 lines
- `core/src/jit/jit_compiler.cpp`: 3,663 lines
- `core/src/jit/jit_runtime.cpp`: 3,320 lines
- `core/stdlib/src/http.cpp`: 2,448 lines
- `core/src/evaluator.cpp`: 2,179 lines

These files increase review risk, slow rebuilds, and make root-cause isolation harder.

### F8 Low: Documentation count drift

- `README.md:297` reports `42` validator fixtures.
- `docs/internals/testing-and-hardening-plan.md:10` and `:54` report `43/43`.

### Confirmed Strengths to Preserve

- Orchestrator environment scrubbing passed: probe `03_orchestrator_env.nva` with parent `NEVAARIZE_AUDIT_SECRET=topsecret` returned `unset|15|path-present`.
- Harness oversized-line drain passed: probe `04_harness_line_limit.nva` with a 16-byte limit returned a 16-byte first line with `trunc1: 1`, preserved the next line `OK`, and reported `trunc2: 0`.
- Harness worker output capture captured all `740000/740000` bytes.
- `system.runProcess` captured all `1048585` bytes from the fast writer.
- Monotonic capabilities, bounded resources, sanitizer suites, differential checks, and the zero-dependency policy remain mandatory regression surfaces.

## Implementation Plan

### Phase 0: Goal Registration and Baseline Reproduction

- [x] Register G003 in `goals/INDEX.md` and keep status active with an append-only timeline.
- [x] Add deterministic repository fixtures that reproduce F1, F2, F3, and F4 and prove F5 through F8 gaps before repairs.
- [x] Record the clean baseline verification results and confirm G001 and G002 remain achieved.
- [x] Map every audit finding to at least one tracked task and one regression test.

### Phase 1: Orchestrator Stdio Integrity

- [x] Create child stdout and stderr pipes as blocking pipes and set only parent read descriptors nonblocking after fork.
- [x] Harden console, harness, and job-store writes against `EINTR` and transient write errors without silent loss.
- [x] Add regression tests for fast external writers, bursty external stderr, Nevaarize children printing at least one megabyte, and job API scripts crossing pipe capacity.
- [x] Assert zero silent loss: every delivered byte appears, and truncation is reported only when the configured output ceiling is exceeded with exact dropped-byte accounting.
- [x] Preserve full output in `harness.runWorker` and `system.runProcess` and add these as permanent regression checks.

### Phase 2: Concurrent Orchestrator Pumping and Cancellation

- [x] Pump all active jobs during wait, status, cancellation, or close paths, or introduce a bounded central poller, without unbounded background threads.
- [x] Cover multiple concurrent jobs, mixed stdout and stderr pressure, timeout, cancel tokens, signals, close, and group kill.
- [x] Prove waiting on one long job does not stall another job and prove no deadlock under TSan, ASan/LSan, UBSan, and stress-GC.
- [x] Keep job-store queue and concurrency limits under the shared realtime resource budget.

### Phase 3: Capability Boundary Contract and External Execution

- [x] Update orchestrator, harness, security, backend, and terminal documentation so capability masks are described strictly as Nevaarize runtime gates that do not sandbox arbitrary executables.
- [x] Make untrusted job execution paths fail closed: the durable job API and harness worker may launch only the Nevaarize runtime, never arbitrary submitted binaries.
- [x] Require explicit opt-in or a separate unsandboxed helper for direct orchestrator calls that launch external executables, or provide an equivalent enforceable boundary.
- [x] Add tests proving capability-zero Nevaarize scripts cannot read, write, network, read environment, or spawn, while external commands are clearly marked as unsandboxed.

### Phase 4: Source-Located Runtime Diagnostics

- [x] Track source spans for runtime errors and JIT frames without changing language syntax or program semantics.
- [x] Render bounded file, line, column, function name, and call stack details across optimized JIT, no-opt JIT, and reference evaluator paths.
- [x] Bound trace depth and total bytes, avoid leaking secret values, and preserve fail-closed error handling.
- [x] Add nested-call, exception-propagation, async, import-boundary, and recursion-overflow diagnostics tests.

### Phase 5: Backend and HTTP Surface

- [x] Add bounded incremental HTTP request and response streaming, including chunked framing and server-sent events, with backpressure, deadlines, and client-abort cleanup.
- [x] Add a Unix-domain HTTP server deployment profile while retaining TLS termination at the audited reverse proxy boundary.
- [x] Add path parameter routing, composable middleware, strict cookie parsing and serialization, and bounded multipart parsing.
- [x] Keep session persistence and database, cache, queue, WebSocket, HTTP/2, and HTTP/3 integrations explicitly documented as retained boundaries with negative contract tests and sidecar adapter guidance.
- [x] Verify backend, product, resource budget, stability, and TSan gates including slow clients, partial writes, aborted streams, header limits, body budgets, and graceful shutdown.

### Phase 6: Developer Tooling and Language Services

- [x] Add `nevaarize fmt` with a check mode, deterministic output, idempotence, parse equivalence, and zero syntax changes.
- [x] Expand LSP with definition, references, rename, document symbols, workspace symbols, signature help, semantic tokens, code actions, and incremental document synchronization.
- [x] Add a source-level DAP debug server with breakpoints, stepping, call stack, and bounded variable inspection over existing source spans.
- [x] Add a deterministic profiler and JIT disassembler output path without external libraries.
- [x] Add a bounded regex standard library module with explicit step or time budgets that prevent catastrophic backtracking.
- [x] Keep external package acquisition outside the zero-dependency core and document local imports as the supported module contract unless a separate future goal changes it.

### Phase 7: Semantic Atomic Decomposition

- [x] Split `jit_expr.cpp`, `jit_stmt.cpp`, `jit_stdlib_bridge.cpp`, `jit_compiler.cpp`, `jit_runtime.cpp`, `http.cpp`, and `evaluator.cpp` into cohesive single-responsibility units.
- [x] Target the repository's approximately 150-line soft cap for new units and leave no file from the audited list above 1,000 lines.
- [x] Preserve JIT image integrity, ABI, register allocation, instruction semantics, public headers, and observable outputs exactly.
- [x] Verify each decomposition batch with `--verify-jit`, sanitizers, invariants, full examples, and benchmark checks before moving to the next batch.

### Phase 8: Documentation Integrity and Final Audit Closure

- [x] Correct the validator fixture count drift in `README.md` and any other stale count found during the audit.
- [x] Add an automated documentation parity check that derives counts from test fixtures and rejects stale claims.
- [x] Re-run the complete audit probe matrix and confirm F1 through F8 are closed or explicitly boundaried with tests.
- [x] Confirm no regression in G001 and G002 benchmark parity, checksum integrity, startup time, or peak RSS.
- [x] Record final verification evidence, complete every checklist item, mark G003 achieved with append-only timeline, and push `devv` and `main`.

## Completion Criteria

- [x] F1 closed: blocking child pipes and parent-only nonblocking reads; fast external writers, Nevaarize children, stderr bursts, and job API output never lose bytes silently, and truncation accounting is exact.
- [x] F2 closed: capability masks are documented and tested strictly as runtime gates; untrusted job paths cannot launch arbitrary binaries, and external orchestrator execution requires an explicit boundary.
- [x] F3 closed: all active jobs are pumped or polled so waiting on one job cannot starve another; multi-job pressure, cancellation, timeout, and TSan tests pass.
- [x] F4 closed: runtime diagnostics include bounded source locations and call stacks across JIT, no-opt JIT, and evaluator paths without secret leakage.
- [x] F5 closed: bounded streaming, Unix-domain HTTP profile, path parameters, middleware, cookie helpers, and multipart parsing are implemented and verified; retained transport and sidecar boundaries are explicit with negative tests.
- [x] F6 closed: formatter, expanded LSP, DAP debug server, profiler, JIT disassembler, and bounded regex module are implemented and documented; external package policy is explicit.
- [x] F7 closed: all seven audited monolithic files are decomposed, no audited file remains above 1,000 lines, and semantic and benchmark parity is preserved.
- [x] F8 closed: fixture count drift is fixed and guarded by an automated documentation parity test.
- [x] All confirmed strengths remain green: environment scrubbing, harness line limits, harness worker output capture, `system.runProcess` output capture, monotonic capabilities, and resource budgets.
- [x] Audit probes and equivalent repository regression tests pass inside the resource-capped Docker sandbox.
- [x] `./scripts/test.sh goals`, `./scripts/test.sh verify`, and `./scripts/test.sh benchmarks` pass with zero regressions and no lost G002 categories.
- [x] G001 and G002 remain achieved, G003 timeline is append-only, working tree is clean, and changes are pushed to `devv` and `main`.

## Verification Evidence

Command: `./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks`
Commit: `ad62909` (final code change; subsequent closure commit records goal and task evidence)
Result: All G003 findings F1 through F8 closed with zero skipped criteria. Goals audit passed with 3 goals validated and 7/7 self-test checks. Full verification passed across release, stress-GC, ASan/LSan, UBSan, TSan, fuzzing, differential, adversarial, invariants, and examples: golden 9/9, negative 9/9, docs 68/68, language hygiene 3/3, installer 31/31, backlog 5/5 (245 targets), validator 43/43, diagnostics 18/18, formatter 8/8, regex 5/5, debug tooling 15/15, orchestrator 17/17, sandbox 9/9, stdlib 10/10, JSON property 2/2, resource budget 22/22, performance contract 4/4, packaging 9/9, LSP 11/11 plus 14/14 extended, product 35/35, adequacy 100/100, stability 134/134, backend 32/32, HTTP extensions 16/16, source-size audit 7 units and parts at 1000 lines or fewer, GC bridge audit 89 entrypoints, longjmp audit 332 sites, runtime handle audit 105 invariants, soundness model 47 states/182 transitions/318 invariants, TSan 6/6, and 1266/1266 examples green. Benchmark matrix passed catalog audit 321 categories across 16 domains, 2849 measured pairs and 40 reasoned not_applicable pairs with checksum parity verified, plus randomized conformance 48/48. Same-environment baseline comparison showed runtime parity within measurement noise across representative categories, with the static binary footprint increase limited to the added G003 feature code.
Task: task-220

- F1: blocking child pipes with parent-only nonblocking reads, EINTR/EAGAIN-safe console and harness writes, and exact truncation accounting. Orchestrator 17/17 and product 35/35 include fast external writers, Nevaarize children, burst stderr, concurrent pumping, and durable job API burst output. Probe 06 exits 0 with truncation accounting at the 1 MiB default cap; probe 09 captures 740000/740000 bytes; probe 11 completes job A with 524293/524293 bytes while waiting on job B.
- F2: orchestrator external executables require explicit `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` opt-in; default probe 01 creation is denied. Nevaarize children remain capability-gated, and durable job API and harness workers use runtime-only execution. Sandbox 9/9 and docs verify the runtime-gate contract.
- F3: active peer job pumping verified by orchestrator 17/17, product 35/35, TSan 6/6, and probe 11 where job A completes and captures all bytes during job B wait without caller pumping.
- F4: source-located bounded runtime diagnostics across optimized JIT, no-opt JIT, and reference evaluator with cached and lazy span metadata, async/import/throw/recursion coverage, and secret redaction. Diagnostics 18/18, validator 43/43, and probes 05, 05b, 12a, 13, 14, and 15 show bounded file, line, column, function frames.
- F5: bounded chunked streaming, SSE, Unix-domain HTTP listener, path-parameter routing, middleware, strict cookie helpers, and bounded multipart parsing. HTTP extensions 16/16 and backend 32/32 cover streaming deadlines, backpressure, client abort, and retained sidecar/transport boundaries.
- F6: deterministic `fmt` with check mode, expanded LSP navigation/symbols/signatures/tokens/code actions/incremental sync, DAP server, deterministic JSON profiler, JIT byte disassembler with spans, and bounded regex module with explicit step budgets. Formatter 8/8, LSP 11/11 plus 14/14, debug tooling 15/15, regex 5/5, docs 68/68.
- F7: all seven audited monolithic units decomposed into included units at or below 1000 lines with behavior and benchmark parity; `tests/invariants/audit_source_size.py` enforces the bound.
- F8: validator, module, and invariant documentation counts aligned and guarded; docs 68/68 includes fixture parity verification.
- Confirmed strengths retained: environment scrubbing, harness line limits, harness worker output capture, `system.runProcess` output capture, monotonic capabilities, and resource budgets with deterministic fixture CPU affinity.
- Retained boundaries explicitly documented with negative tests: in-process TLS, HTTP/2, HTTP/3, WebSocket transport, database/cache/queue wire drivers, session persistence stores, and external package manager acquisition.
- G001 and G002 remain achieved; G003 timeline is append-only and closes via task 220.

## Timeline

- 2026-12-25T06:06:05+07:00: goal created and registered as G003 in active status with the complete audit baseline, remediation plan, retained boundaries, and verification requirements.
- 2026-12-25T07:39:00+00:00: completed F1 through F8 remediation, final full verification passed with adequacy 100/100, stability 134/134, TSan 6/6, invariants and examples green, audit probe matrix rerun, and benchmarks matrix checksum parity verified.
- 2026-12-25T07:40:00+00:00: goal achieved with all completion criteria checked, working tree clean, and verified changes published to devv and main.
