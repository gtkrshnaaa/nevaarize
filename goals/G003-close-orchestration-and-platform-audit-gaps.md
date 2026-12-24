---
id: G003
title: Close Nevaarize orchestration and platform audit gaps
status: active
priority: critical
created_at: 2026-12-25T06:06:05+07:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh verify && ./scripts/test.sh benchmarks"
task: null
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

- [ ] Register G003 in `goals/INDEX.md` and keep status active with an append-only timeline.
- [ ] Add deterministic repository fixtures that reproduce F1, F2, F3, and F4 and prove F5 through F8 gaps before repairs.
- [ ] Record the clean baseline verification results and confirm G001 and G002 remain achieved.
- [ ] Map every audit finding to at least one tracked task and one regression test.

### Phase 1: Orchestrator Stdio Integrity

- [ ] Create child stdout and stderr pipes as blocking pipes and set only parent read descriptors nonblocking after fork.
- [ ] Harden console, harness, and job-store writes against `EINTR` and transient write errors without silent loss.
- [ ] Add regression tests for fast external writers, bursty external stderr, Nevaarize children printing at least one megabyte, and job API scripts crossing pipe capacity.
- [ ] Assert zero silent loss: every delivered byte appears, and truncation is reported only when the configured output ceiling is exceeded with exact dropped-byte accounting.
- [ ] Preserve full output in `harness.runWorker` and `system.runProcess` and add these as permanent regression checks.

### Phase 2: Concurrent Orchestrator Pumping and Cancellation

- [ ] Pump all active jobs during wait, status, cancellation, or close paths, or introduce a bounded central poller, without unbounded background threads.
- [ ] Cover multiple concurrent jobs, mixed stdout and stderr pressure, timeout, cancel tokens, signals, close, and group kill.
- [ ] Prove waiting on one long job does not stall another job and prove no deadlock under TSan, ASan/LSan, UBSan, and stress-GC.
- [ ] Keep job-store queue and concurrency limits under the shared realtime resource budget.

### Phase 3: Capability Boundary Contract and External Execution

- [ ] Update orchestrator, harness, security, backend, and terminal documentation so capability masks are described strictly as Nevaarize runtime gates that do not sandbox arbitrary executables.
- [ ] Make untrusted job execution paths fail closed: the durable job API and harness worker may launch only the Nevaarize runtime, never arbitrary submitted binaries.
- [ ] Require explicit opt-in or a separate unsandboxed helper for direct orchestrator calls that launch external executables, or provide an equivalent enforceable boundary.
- [ ] Add tests proving capability-zero Nevaarize scripts cannot read, write, network, read environment, or spawn, while external commands are clearly marked as unsandboxed.

### Phase 4: Source-Located Runtime Diagnostics

- [ ] Track source spans for runtime errors and JIT frames without changing language syntax or program semantics.
- [ ] Render bounded file, line, column, function name, and call stack details across optimized JIT, no-opt JIT, and reference evaluator paths.
- [ ] Bound trace depth and total bytes, avoid leaking secret values, and preserve fail-closed error handling.
- [ ] Add nested-call, exception-propagation, async, import-boundary, and recursion-overflow diagnostics tests.

### Phase 5: Backend and HTTP Surface

- [ ] Add bounded incremental HTTP request and response streaming, including chunked framing and server-sent events, with backpressure, deadlines, and client-abort cleanup.
- [ ] Add a Unix-domain HTTP server deployment profile while retaining TLS termination at the audited reverse proxy boundary.
- [ ] Add path parameter routing, composable middleware, strict cookie parsing and serialization, and bounded multipart parsing.
- [ ] Keep session persistence and database, cache, queue, WebSocket, HTTP/2, and HTTP/3 integrations explicitly documented as retained boundaries with negative contract tests and sidecar adapter guidance.
- [ ] Verify backend, product, resource budget, stability, and TSan gates including slow clients, partial writes, aborted streams, header limits, body budgets, and graceful shutdown.

### Phase 6: Developer Tooling and Language Services

- [ ] Add `nevaarize fmt` with a check mode, deterministic output, idempotence, parse equivalence, and zero syntax changes.
- [ ] Expand LSP with definition, references, rename, document symbols, workspace symbols, signature help, semantic tokens, code actions, and incremental document synchronization.
- [ ] Add a source-level DAP debug server with breakpoints, stepping, call stack, and bounded variable inspection over existing source spans.
- [ ] Add a deterministic profiler and JIT disassembler output path without external libraries.
- [ ] Add a bounded regex standard library module with explicit step or time budgets that prevent catastrophic backtracking.
- [ ] Keep external package acquisition outside the zero-dependency core and document local imports as the supported module contract unless a separate future goal changes it.

### Phase 7: Semantic Atomic Decomposition

- [ ] Split `jit_expr.cpp`, `jit_stmt.cpp`, `jit_stdlib_bridge.cpp`, `jit_compiler.cpp`, `jit_runtime.cpp`, `http.cpp`, and `evaluator.cpp` into cohesive single-responsibility units.
- [ ] Target the repository's approximately 150-line soft cap for new units and leave no file from the audited list above 1,000 lines.
- [ ] Preserve JIT image integrity, ABI, register allocation, instruction semantics, public headers, and observable outputs exactly.
- [ ] Verify each decomposition batch with `--verify-jit`, sanitizers, invariants, full examples, and benchmark checks before moving to the next batch.

### Phase 8: Documentation Integrity and Final Audit Closure

- [ ] Correct the validator fixture count drift in `README.md` and any other stale count found during the audit.
- [ ] Add an automated documentation parity check that derives counts from test fixtures and rejects stale claims.
- [ ] Re-run the complete audit probe matrix and confirm F1 through F8 are closed or explicitly boundaried with tests.
- [ ] Confirm no regression in G001 and G002 benchmark parity, checksum integrity, startup time, or peak RSS.
- [ ] Record final verification evidence, complete every checklist item, mark G003 achieved with append-only timeline, and push `devv` and `main`.

## Completion Criteria

- [ ] F1 closed: blocking child pipes and parent-only nonblocking reads; fast external writers, Nevaarize children, stderr bursts, and job API output never lose bytes silently, and truncation accounting is exact.
- [ ] F2 closed: capability masks are documented and tested strictly as runtime gates; untrusted job paths cannot launch arbitrary binaries, and external orchestrator execution requires an explicit boundary.
- [ ] F3 closed: all active jobs are pumped or polled so waiting on one job cannot starve another; multi-job pressure, cancellation, timeout, and TSan tests pass.
- [ ] F4 closed: runtime diagnostics include bounded source locations and call stacks across JIT, no-opt JIT, and evaluator paths without secret leakage.
- [ ] F5 closed: bounded streaming, Unix-domain HTTP profile, path parameters, middleware, cookie helpers, and multipart parsing are implemented and verified; retained transport and sidecar boundaries are explicit with negative tests.
- [ ] F6 closed: formatter, expanded LSP, DAP debug server, profiler, JIT disassembler, and bounded regex module are implemented and documented; external package policy is explicit.
- [ ] F7 closed: all seven audited monolithic files are decomposed, no audited file remains above 1,000 lines, and semantic and benchmark parity is preserved.
- [ ] F8 closed: fixture count drift is fixed and guarded by an automated documentation parity test.
- [ ] All confirmed strengths remain green: environment scrubbing, harness line limits, harness worker output capture, `system.runProcess` output capture, monotonic capabilities, and resource budgets.
- [ ] Audit probes and equivalent repository regression tests pass inside the resource-capped Docker sandbox.
- [ ] `./scripts/test.sh goals`, `./scripts/test.sh verify`, and `./scripts/test.sh benchmarks` pass with zero regressions and no lost G002 categories.
- [ ] G001 and G002 remain achieved, G003 timeline is append-only, working tree is clean, and changes are pushed to `devv` and `main`.

## Verification Evidence

Pending implementation. The audit baseline at `eaa5645` remains the reproduction reference until every completion criterion passes.

## Timeline

- 2026-12-25T06:06:05+07:00: goal created and registered as G003 in active status with the complete audit baseline, remediation plan, retained boundaries, and verification requirements.
