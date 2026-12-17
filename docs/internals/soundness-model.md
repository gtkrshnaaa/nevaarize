# Core Soundness and Stability Model

This document defines the semi-formal soundness and stability model for the Nevaarize runtime core on Linux x86-64-v2. It specifies assumptions, state invariants, transition obligations, and the executable checks that discharge them. It is a rigorous engineering model backed by model checking, mechanical source audits, sanitizers, differential execution, and fault injection, not a mechanized proof assistant development.

## 1. Scope and Assumptions

- **Target and dependencies**: static Linux x86-64-v2 release binary with pure C++26 standard library and POSIX system interfaces only. No external runtime, compiler plugin, or NSS plugin is required.
- **Syntax stability**: the existing lexer, parser, and AST contract are unchanged. Hardening changes only reject invalid runtime states that were previously undefined or unsafe.
- **Floating point**: default strict sequential IEEE-754 evaluation is preserved in optimized JIT, no-opt JIT, and the reference evaluator. Float reassociation remains opt-in through `NEVAARIZE_FLOAT_REASSOC=1`.
- **Resource policy**: allocation budgets, handle limits, parser depth, call depth, JSON/HTTP limits, and container memory caps may fail valid programs with a documented error, but must never produce an engine fault.
- **Environment**: Linux kernel semantics, valid machine code emitted by the JIT verifier, and correct hardware are trusted. Hardware faults, kernel bugs, and memory corruption outside the runtime are outside the model.

## 2. Semantic Soundness Statement

Let `P` be a syntactically valid Nevaarize program and `E` an environment within configured resource limits. Define observable behavior as stdout bytes, exit status class, and diagnostic classification.

- **S1 (Mode parity)**: for every valid, deterministic `P` that stays within the language contract, `JIT_opt(P) = JIT_noopt(P) = Eval(P)`.
- **S2 (Error partition)**: every terminating execution of `P` ends in one of three classes: `Success`, `UserError` (syntax, type, undefined name, uncaught language exception), or `ResourceFailure` (catchable OOM, handle limit, depth limit, timeout). `EngineFault` is outside the allowed outcome set.
- **S3 (Bridge unwind safety)**: a runtime error raised from a JIT bridge either unwinds through the generated exception frame or returns a documented fail-closed policy result; it never crosses a live C++ RAII object with a non-trivial destructor.
- **S4 (State-machine safety)**: every handle-based subsystem satisfies its state transitions for create, valid operation, invalid/freed operation, close, and release; invalid operations return documented defaults or raise catchable language errors and never dereference freed storage.
- **S5 (Resource failure containment)**: allocation failure at any injected index produces either a successful execution or a catchable/defined resource error with no leak, crash, or partial mutation visible to the program.

## 3. Core State Components and Invariants

### 3.1 Value Representation and GC Heap

The JIT value domain is a pair `(value, tag)` with tags: `INT=0`, `FLOAT=1`, `BOOL=2`, `NIL=3`, `STRING=4`, `ARRAY=5`, `MAP=6`, `STRUCT=7`, `ASYNC_HANDLE=10`. Reference tags are exactly `{4,5,6,7,10}`.

GC and object invariants:

- **G1 (Tracked payloads)**: all heap strings, arrays, maps, and structs are allocated payloads tracked by `GarbageCollector` or `SharedMemoryRegion`. Checked accessors verify header ownership before reading magic fields.
- **G2 (Magic and bounds)**: valid array objects have `magic == JIT_ARRAY_MAGIC`, `0 <= size <= capacity` and `capacity <= 2^40`; maps have `magic == JIT_MAP_MAGIC`, `0 < capacity <= 2^34`, and `0 <= size <= capacity`; strings have `magic == JIT_STRING_MAGIC` and `0 <= length <= 2^50`; structs have `magic == JIT_STRUCT_MAGIC` and bounded field counts.
- **G3 (Forwarding termination)**: array/map growth may leave a stale alias whose header has `size < 0` and whose first slot points to the replacement. Forwarding resolution follows at most 64 hops and validates each target header, so cyclic or malformed forwarding chains fail closed.
- **G4 (Precise roots)**: JIT frames publish slot maps and safepoint register snapshots; GC scans typed slots and explicit roots only, never arbitrary native stack words.
- **G5 (Deferred collection)**: `JITExecutionGuard` increments `nvaGcRuntimeGuardDepth`, preventing collection while a native helper holds unrooted temporary pointers.
- **G6 (Allocation failures)**: allocation failure occurs before a new object becomes program-visible; temporary state can be reclaimed by GC and no C++ heap resource is skipped by a longjmp.

### 3.2 Longjmp Error Boundary

Language exceptions raised inside JIT execution leave native bridge frames with `longjmp`/register restore, so C++ destructors do not run. Therefore:

- **B1**: direct calls to `jit_raise_runtime_error`, `jit_fail_runtime`, `jit_throw_from_runtime`, and the raising guard helpers must occur only when no heap-owning local (`std::string`, `std::vector`, maps, streams, smart pointers), no lock guard, and no active catch exception object is in scope.
- **B2**: values that may raise are formatted into stack buffers or validated before constructing temporary C++ objects.
- **B3**: string allocation helper `jit_try_alloc_string_copy` returns `nullptr` on failure so callers can release scoped locals before raising OOM.
- **B4**: async argument/result cloning returns a failure flag instead of raising while locks, vectors, or maps are active.
- **B5**: runtime helpers validate receiver/value ownership and types before dereferencing and raise catchable errors or return documented defaults.

### 3.3 Synchronization and Handle State Machines

All handle registries map positive integer handles to shared entries under a mutex. Creation returns a new handle or `-1` at the handle cap; invalid, zero, negative, unknown, and freed handles are rejected without touching dereferenced storage.

| Subsystem | States | Required transitions | Safety invariants |
|:---|:---|:---|:---|
| Mutex | absent, unlocked, locked | create -> unlocked; lock: unlocked -> locked; unlock: locked -> unlocked; free: unlocked -> absent | unlock on unlocked/absent returns 0; free on locked/absent returns 0; never destroys a locked mutex |
| Semaphore | absent, open(count >= 0), closed | create -> open(0); post increments; wait decrements or blocks; free closes and wakes waiters | count never negative; free wakes all waiters returning 0; post/wait after free return 0 |
| Channel | absent, open(queue <= cap if cap > 0), closed | send enqueues/appends or blocks at cap; recv/tryRecv dequeue; close wakes waiters; free closes and removes | queue never exceeds capacity; send on closed returns 0; recv empty/closed returns 0; tryRecv empty returns -1 |
| Cancel token | absent, active, cancelled | cancel sets flag; free removes | invalid/freed cancel/query return 0; free idempotent returns 0 |
| Atomic cell | absent, live(value) | add/get/set/cas | invalid/freed operations return 0 without touching memory |
| Buffer/view | absent, live | create/append/reserve/read/free | invalid/freed reads/writes return -1/0/empty; limits enforced before allocation |
| JSON stream | absent, incomplete, complete, failed | create/feed/finish/reset/free | invalid/freed returns -1, `"invalid stream handle"`, or nil; failed remains failed until reset; trailing data fails |
| System file | absent, open | open/read/write/seek/flush/close | invalid/freed returns empty/-1/0; allocation failure returns empty |
| Net socket | absent, open/listening/connected/bound | bind/listen/accept/connect/send/recv/close | invalid/freed returns -1/empty/0; capability bit gates entry; fd closed once |
| HTTP server | absent, created, running, stopped | create/route/listen async/stats/stop | invalid handles raise catchable language error; listener socket is atomic; stop detaches listener, joins accept thread, closes fd once, drains workers |
| Async task | absent, registered(pending/ready/failed), consumed | spawn/await/status/free | absent pointer never dereferenced; await consumes registry entry and frees arena once; failure propagates as catchable language exception; status invalid returns `"invalid"` |

### 3.4 Codegen Fast-Path Guards

- **C1 (Index read/write)**: optimized `INDEX_ACCESS` and `INDEX_ASSIGN` test the dynamic tag (`ARRAY=5` or `MAP=6`) before the array fast path and call a catchable error helper otherwise. Valid array pointers therefore keep the unchecked forwarding fast path without per-access ownership lookup.
- **C2 (Member access)**: struct field access/stores check the receiver tag equals `STRUCT=7` before direct field loads/stores; `.length` checks the receiver tag is `STRING`, `ARRAY`, or `MAP`; otherwise a catchable runtime error is raised.
- **C3 (Array methods)**: member and namespace string/array/map helpers validate affected objects through checked helpers and raise catchable type errors or return documented defaults.

### 3.5 Concurrency and Soak

- **T1 (HTTP stop/accept synchronization)**: `HTTPServer::serverSocket_` is atomic; `stop()` exchanges it with `-1`, shuts down the listener to wake poll, joins the accept thread, then closes the descriptor. Worker queue/idle connection state is protected by its mutexes and atomics.
- **T2 (Resolver concurrency)**: host lookup state is thread-local except read-only constant configuration; DNS transaction IDs and sockets are per lookup, validated and bounded by timeout.
- **T3 (Typed TSan gate)**: async sync primitives, async error/cloning, HTTP loopback client/server concurrency, existing async concurrency/torture fixtures, and the full resolver suite (including concurrent DNS and HTTP localhost) execute under ThreadSanitizer.
- **T4 (Bounded soak)**: repeated mixed-lifetime arrays, maps, JSON parse/stringify, buffers, streams, views, semaphores, and async tasks run under a hard GC memory budget across release/no-opt/stress-GC/ASan; release/native RSS is capped and leaks are caught by LSan.

## 4. Executable Proof Obligations

| Obligation | Model / invariant | Executable evidence |
|:---|:---|:---|
| Semantics parity | S1 | `tests/stability/run_stability.py` valid parity, `tests/fuzz/run_grammar_matrix.py`, `tests/differential/diff_runner.py` |
| Error containment | S2, G6 | stability user-error/resource clusters, `tests/stability/run_fault_injection.py`, `tests/adversarial/run_failure_injection.py` |
| Bridge unwind safety | S3, B1-B4 | `tests/invariants/audit_bridge_error_paths.py`, ASan/LSan caught-error fixtures |
| Value/GC validation | G1-G5 | `tests/invariants/gc_invariants.cpp`, `audit_gc_bridges.py`, checked helpers in `core/include/jit_internal.hpp` |
| Fail-closed values and codegen guards | B5, C1-C3 | `tests/invariants/audit_runtime_handles.py`, `tests/stability/fixtures/hardening/01-malformed-values.nva` |
| Handle state machines | S4 | `tests/invariants/check_soundness_model.py`, `tests/stability/fixtures/hardening/02-malformed-handles.nva`, `03-invalid-states.nva` |
| Concurrency invariants | T1-T3 | `tests/concurrency/run_tsan.py` (sync, HTTP, resolver, async) |
| Bounded memory/lifetime | T4 | `tests/stability/run_soak.py`, LSan/ASan full valid and example suites |

The executable model checker `tests/invariants/check_soundness_model.py` exhaustively explores bounded reachable states for mutex, semaphore, channel, JSON stream, async task, and buffer handle machines and verifies 300+ state/structural invariants. `tests/invariants/audit_runtime_handles.py` mechanically checks fail-closed source contracts, and `audit_bridge_error_paths.py` audits every direct raise site.

## 5. Non-Claims and Boundaries

- The state machines are bounded abstractions of the C++ implementation; the checker proves the modeled transitions and source-level structural contracts, not arbitrary C++ execution.
- Formal verification does not substitute for sanitizer, fuzzing, Valgrind, TSan, or full-example integration gates.
- A valid program that exceeds configured memory, handle, depth, or network limits is allowed to fail through a documented resource path. Engine stability requires that such failure never escapes the user/resource error boundary as a crash, leak, sanitizer report, or JIT verifier/invariant violation.
- The reference evaluator is used as a semantic oracle for differential checks in release builds; sanitizer coverage targets the production JIT runtime.
