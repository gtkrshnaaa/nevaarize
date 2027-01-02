#include "docs_internal.hpp"

namespace nevaarize::docs::detail {

std::string_view stdlib() {
    return R"NVA_DOC(STANDARD LIBRARY
================
The standard library is implemented natively in C++26 and requires no external
packages. Import a module with:

  import stdlib <module> as <alias>

Method metadata is validated case-insensitively by -grammar; prefer the
documented capitalization in source. Every module call is wired through both
the JIT bridge and the reference evaluator.

GLOBAL BUILT-INS
----------------
  print(args...)     print values separated by spaces with trailing newline
  write(args...)     print values separated by spaces without newline
  len(value)         byte length of strings, element count of arrays/maps
  type(value)        numeric type tag (0 int, 1 float, 2 bool, 3 nil, 4 string,
                     5 array, 6 map, 7 struct, 8 function, 9 native, 10 async)
  int(value)         strict conversion to 64-bit integer
  float(value)       strict conversion to IEEE-754 double
  str(value)         deterministic string conversion
  Range(start, end)  integer array covering [start, end)
  simd               implicit namespace alias available without import

MODULE DIRECTORY (23 MODULES)
-----------------------------
  ai              Deep learning models, tensors, layers, losses, optimizers
  baremetal       Linux x86-64 virtual memory, typed raw regions, kernel events, W^X exec helpers
  buffer          Mutable byte buffers with explicit handles and release
  claw            HTML parsing, CSS selection, CSV/JSON extraction
  codegen         Universal polyglot code generation and atomic project scaffolding
  crypto          Secure random, SHA-256/512, HMAC, PBKDF2, HKDF, ChaCha20-Poly1305 AEAD, hex/base64
  csv             RFC 4180 CSV parsing and serialization
  edit            Atomic surgical source file editing, line slices, and unified diffs
  harness         Headless JSON line transport, capabilities, jobs, workers
  http            HTTP/1.1 server, routes, keep-alive client, stats, JSON helpers
  io              Console and file input/output routines
  json            RFC 8259 parser, RFC 6901 pointer, RFC 7396 patch, token streams
  lock            Mutexes, read-write locks, wait groups, semaphores, channels, cancel tokens, atomics
  math            Math, trigonometric, rounding, PRNG, constants PI and E
  net             TCP, UDP, Unix domain sockets with capability gating
  orchestrator    Supervised process jobs, process-group signals, streaming
  regex           Bounded byte-oriented regular expressions with step budgets
  simd            Hardware feature detection and vector math helpers
  string          String transforms, searching, UTF-8, code points, views
  system          File handles, filesystem, env, argv, process execution, exit
  task            Task inspection, awaiting, task memory release
  time            Monotonic/real clocks, formatting, sleep
  websocket       Native RFC 6455 WebSocket client and server

Use 'nevaarize docs module <name>' or 'nevaarize docs <name>' for a reference.
Canonical Markdown references for all 23 modules live in docs/stdlib/.

CAPABILITIES
------------
Native entry points check the process capability mask, default 15:

  bit 1 (value 1)  CAP_FS_READ   filesystem reads and file path operations
  bit 2 (value 2)  CAP_FS_WRITE  filesystem writes and mutations
  bit 4 (value 4)  CAP_NET       socket/HTTP network operations
  bit 8 (value 8)  CAP_ENV       environment reads/writes

NEVAARIZE_CAPABILITY_MASK selects the startup ceiling. harness.setCapabilities
is monotonic: it only clears bits and returns the effective mask, so dropped
capabilities cannot be re-enabled. orchestrator.setCapabilities(handle, mask)
assigns a per-job mask intersected with the parent mask. Denied operations fail
closed with documented return values such as -1, 0, or empty strings. Child
processes receive scrubbed environments and hardened startup limits.

RESOURCE POLICY SUMMARY
-----------------------
Capacity defaults are derived in realtime by the shared resource budget from
container cgroup v2/v1 metrics when limited, otherwise host MemAvailable, CPU
quota/affinity, and Linux PSI pressure. Smart limits shrink under pressure,
restore smoothly when idle, retain last valid values when stale, and can be
overridden exactly with NEVAARIZE_* environment variables. Set
NEVAARIZE_SMART_LIMITS=0 to restore legacy static defaults.

  NEVAARIZE_SMART_LIMITS              1 enables derived defaults; 0 uses legacy defaults
  NEVAARIZE_RESOURCE_REFRESH_MS       Resource probe interval in ms (10..60000), default 500
  NEVAARIZE_RESOURCE_LOG              Set 1 to emit startup budget summary on stderr
  NEVAARIZE_MAX_MEMORY_BYTES          tracked GC heap budget
  NEVAARIZE_MAX_PARSE_DEPTH           parser nesting limit (default 16384)
  NEVAARIZE_MAX_CALL_DEPTH             JIT recursion guard
  NEVAARIZE_MAX_HANDLES                per-manager handle cap
  NEVAARIZE_JSON_MAX_BYTES/DEPTH       JSON payload and nesting limits
  NEVAARIZE_MAX_ASYNC_QUEUE            async thread pool backlog cap
  NEVAARIZE_BUFFER_MAX_BYTES/TOTAL     buffer capacity limits
  NEVAARIZE_HARNESS_MAX_LINE_BYTES/JOBS  harness frame and job caps
  NEVAARIZE_ORCHESTRATOR_*             process job caps, output, timeout, grace
  NEVAARIZE_HTTP_*                     HTTP header/body/timeout/connection caps
  NEVAARIZE_WORKER_MEMORY_BYTES        child address-space limit (derived 64 MiB..4 GiB)
  NEVAARIZE_WORKER_NOFILE              child file descriptor limit (default 256)
  NEVAARIZE_WORKER_FSIZE_BYTES         child file size limit (default 64 MiB)
  NEVAARIZE_WORKER_MAX_PROCESSES       child process limit (default 256)
  NEVAARIZE_LOG_LEVEL                  debug/info/warn/error structured logs

Run 'nevaarize docs environment' for defaults and detailed semantics.

MODULE QUICK REFERENCE
----------------------
  import stdlib math as m          m.Sqrt(16), m.Pow(2, 10), m.RandomInt(1, 6)
  import stdlib time as t          t.nanos(), t.millis(), t.sleep(50), t.format()
  import stdlib io as io           io.Println("hi"), io.ReadFile(path), io.WriteFile(path, text)
  import stdlib json as j          j.ParseJSONString(text), j.Stringify(value), j.IsValid(text)
  import stdlib csv as c           c.ParseCSVString(text), c.ParseCSV(path), c.WriteCSV(path, rows)
  import stdlib string as s        s.trim(text), text.split(","), s.join(["a", "b"], "|")
  import stdlib buffer as b        h = b.create(64); b.append(h, "x"); b.toString(h); b.free(h)
  import stdlib crypto as cr       cr.SHA256Hex("abc"), cr.HexEncode(cr.RandomBytes(16))
  import stdlib net as net         net.tcpListen("127.0.0.1", 0), net.send(...), net.recv(...)
  import stdlib system as sys      sys.args(), sys.env("HOME"), sys.runProcess(...)
  import stdlib lock as syn        syn.mutexCreate(), syn.atomicAdd(h, 1), syn.cancelCreate()
  import stdlib harness as h       h.metricSet("m", 1), h.runWorker(script, input, 1000)
  import stdlib http as http       http.Server(0), http.Route(...), http.Request(...)
  import stdlib orchestrator as orch  orch.create("/bin/sh", ["-c", "..."]); orch.start(job)
  import stdlib ai as ai           ai.Sequential(), ai.Linear(2, 2), ai.MatMul(a, b)
  import stdlib simd as sm         sm.detect(), sm.level(), sm.add([1.0], [2.0])
  import stdlib claw as cw         cw.CrawlString(html), cw.Select(dom, "a"), cw.SaveJSON(path, rows)
  import stdlib task as a          a.isTask(task), a.status(task), a.free(task), a.await(task)

For deeper details read 'nevaarize docs module <name>' and docs/stdlib/README.md.
)NVA_DOC";
}

std::string_view security() {
    return R"NVA_DOC(SECURITY AND SAFETY MODEL
========================
Nevaarize is designed for a Linux x86-64 deployment boundary with zero external
runtime dependencies, explicit capability gates, bounded resources, and static
release builds.

DEPENDENCY POLICY
-----------------
Allowed sources are the C++26 standard library, compiler intrinsic headers
(cpuid.h, immintrin.h), allowlisted POSIX/Linux interfaces, and local project
headers. Forbidden content includes external headers, -l link flags, dynamic
loading APIs (dlopen/dlsym/LoadLibrary), package manifests, vendored directories,
prebuilt archives, and third-party build systems.

The Makefile runs scripts/check_dependencies.py --source-only before compiling
and audits the final binary linkage after linking. Release binaries are built
statically against the allowlisted system runtime libraries.

CAPABILITY MASK AND PROCESS SANDBOX
-----------------------------------
The process starts with capability mask 15 unless NEVAARIZE_CAPABILITY_MASK sets
a lower startup ceiling. harness.setCapabilities(mask) is monotonic and can
only clear bits; dropped capabilities cannot be re-enabled by script code:

  1  filesystem read
  2  filesystem write
  4  network access
  8  environment access

orchestrator.setCapabilities(handle, mask) assigns per-job child masks that are
intersected with the parent mask. All native stdlib entry points that touch
files, sockets, HTTP, environment, worker processes, and capability-gated
helpers validate the relevant bit.

Child processes launched by runWorker, orchestrator, and system.runProcess get
scrubbed environments (PATH, LANG, LC_ALL, LC_CTYPE, TZ, explicit orchestrator
overrides, and the effective NEVAARIZE_CAPABILITY_MASK), PR_SET_NO_NEW_PRIVS,
disabled dumpability, umask 077, zero core dumps, bounded CPU/memory/file-size/
file-descriptor/process rlimits, closed extra descriptors, and process-group
timeout kills. Capability denial never silently escalates; functions fail closed
with documented sentinel values. In-process hardening does not replace outer
systemd or container cgroups v2 and Linux namespace isolation.

RESOURCE BOUNDARIES
-------------------
The runtime enforces configurable ceilings for GC heap memory, parser depth,
call depth, JSON size/depth, handle counts, async queues, buffers, harness lines
and jobs, HTTP headers/body/connections/timeouts, and orchestrator jobs/output.
Limits are documented in 'nevaarize docs environment'. Resource exhaustion must
produce a deterministic error or documented policy result, not corruption or an
uncontrolled host OOM. The scripts/test.sh Docker sandbox enforces 50 percent of
currently free CPU/RAM plus a swap limit equal to memory.

HTTP AND BACKEND BOUNDARY
-------------------------
The built-in HTTP/1.1 server and client intentionally do not implement TLS. Put
an audited reverse proxy (Envoy, nginx, Caddy, or equivalent) in front for
public traffic and outbound HTTPS dependencies. Keep listeners on 127.0.0.1 when
co-located with the proxy and set NEVAARIZE_HTTP_BIND_ADDR explicitly.

Server defaults are bounded and environment-aware: 64 KiB headers, 5 second
read/write deadlines, derived 1 MiB..16 MiB request bodies, derived 1 MiB..512 MiB
active body budget, derived 64..16384 active connections, and derived 2..32
workers. Excess connections or active bodies receive overload rejection.
Explicit NEVAARIZE_HTTP_* values override derived defaults and 0 disables the
corresponding limit.
Request parsing rejects malformed request lines, invalid header names/values,
conflicting duplicate Content-Length, simultaneous Content-Length and
Transfer-Encoding, and unsupported transfer encodings. The outbound client keeps
bounded thread-local keep-alive connections, parses exact response framing
incrementally, rejects conflicting framing headers and malformed responses, and
retries stale pooled sockets once only for idempotent methods. Outbound HTTPS
URLs are rejected by the client; terminate TLS at the proxy.

PROCESS SUPERVISION
-------------------
The orchestrator module spawns children after capability checks, applies
per-job capability masks and scrubbed environments (explicit setEnv overrides
only; NEVAARIZE_CAPABILITY_MASK is reserved), builds executable lookup before
fork, creates a per-job process group, closes stdin to /dev/null, and bounds
captured stdout/stderr per stream. Child startup applies PR_SET_NO_NEW_PRIVS,
disabled dumpability, umask 077, zero core dumps, bounded CPU/memory/file-size/
file-descriptor/process rlimits, and closes extra descriptors. Cancel sends
SIGTERM to the group and escalates to SIGKILL after the grace period. Children
run with the same UID and permissions as the parent; use outer systemd or
container boundaries with cgroups v2 and Linux namespaces for stronger isolation.

CRYPTO AND TOKENS
-----------------
The crypto module provides dependency-free secure random bytes, SHA-256,
HMAC-SHA-256, bounded PBKDF2-HMAC-SHA-256, constant-time equality, hex, and
canonical base64. Use constant-time equality for tokens/MACs rather than ==.
Never bake secrets into client bundles or expose private credentials through
IR/compiler/runtime logs.

ASYNC AND ERROR SAFETY
----------------------
JIT native bridge calls run under JITExecutionGuard so longjmp-based runtime
errors cannot bypass C++ destructors. GC roots are explicitly registered and
audited; malformed values and invalid handles fail closed across release,
stress-GC, ASan/LSan, UBSan, and TSan gates.

CANONICAL SECURITY MODEL
------------------------
The repository-level threat model, trust boundaries, residual risks, deployment
checklist, and verification mapping live in docs/SECURITY.md. This terminal
topic summarizes runtime controls; see docs/SECURITY.md for the complete
boundary contract. TLS termination belongs at an audited reverse proxy, and
database, cache, queue, and outbound HTTPS integrations belong behind private
sidecar adapters.

REPORTING BOUNDARIES
--------------------
When running untrusted scripts, execute inside the Docker sandbox via
./scripts/test.sh run or test commands, inspect exit status, and keep host
credentials out of the workspace and containers.
)NVA_DOC";
}

std::string_view environment() {
    return R"NVA_DOC(ENVIRONMENT AND RESOURCE POLICY
================================
Nevaarize limits are controlled by NEVAARIZE_* environment variables.
Capacity defaults are derived in realtime by a shared ResourceBudget from the
effective container cgroup v2/v1 limit or host headroom (MemAvailable, CPU
quota/affinity, and Linux PSI pressure when available). A finite cgroup limit
ignores host /proc/meminfo. Snapshots refresh every 500 ms by default, shrink
quickly under pressure, restore smoothly when idle, retain last valid values on
probe failure, and mark stale state. Explicit env values override derived
defaults exactly; 0 keeps its documented unlimited or disabled meaning.

RESOURCE BUDGET CONTROLS
------------------------
  NEVAARIZE_SMART_LIMITS
      Default 1 derives capacity limits in realtime. Set 0 to restore legacy
      static defaults.
  NEVAARIZE_RESOURCE_REFRESH_MS
      Probe refresh interval in milliseconds (10..60000). Default 500.
  NEVAARIZE_RESOURCE_LOG
      Set 1 to emit effective source, headroom, and limit summary on stderr at
      startup. Default disabled.

EXECUTION AND DIAGNOSTICS
-------------------------
  NEVAARIZE_FLOAT_REASSOC
      Default unset/0: strict sequential IEEE-754 accumulation rounding in all
      paths. Set to 1 only for benchmark experiments that accept reassociation.
  NEVAARIZE_CAPABILITY_MASK
      Startup capability ceiling (0..15) and inherited child mask; runtime
      setCapabilities only clears bits and cannot re-enable dropped bits.
  NEVAARIZE_GC_VERIFY
      Set to 1 in STRESS_GC builds to enable GC invariant verification.
  NEVAARIZE_FAIL_ALLOC_AT
      Debug-only allocation fault injection index; ignored by release builds.
  NEVAARIZE_LOG_LEVEL
      Minimum structured log level: debug, info, warn, error. Default info.
  NEVAARIZE_RENDER_MAX_DEPTH
      Maximum container print recursion depth. Default unlimited (cycles are
      still detected).
  NEVAARIZE_RENDER_MAX_ELEMENTS
      Maximum container print elements. Default unlimited.

COMPILER, PARSER, AND MEMORY
----------------------------
  NEVAARIZE_MAX_MEMORY_BYTES      Tracked GC heap budget; smart default derives
                                  from realtime cgroup or host headroom with
                                  safety reserve. Explicit 0 is unlimited.
  NEVAARIZE_MAX_PARSE_DEPTH       Parser nesting depth limit. Default 16384.
  NEVAARIZE_MAX_CALL_DEPTH        JIT call depth override; defaults from thread
                                  stack bounds.
  NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH  Reference evaluator call depth. Default 16384.
  NEVAARIZE_MAX_HANDLES           Per-manager buffer, view, stream, socket,
                                  file, session, and orchestrator job handle cap.
                                  Smart default derives 1024..65536 from memory
                                  headroom; explicit 0 is unlimited.
  NEVAARIZE_MAX_ASYNC_QUEUE       Async thread pool queue limit. Smart default
                                  derives 64..4096 from memory headroom;
                                  explicit 0 is unlimited.

DATA AND STDLIB LIMITS
----------------------
  NEVAARIZE_JSON_MAX_BYTES        JSON payload byte limit (0 unlimited).
  NEVAARIZE_JSON_MAX_DEPTH        JSON nesting depth limit. Default 512.
  NEVAARIZE_BUFFER_MAX_BYTES      Single buffer capacity limit. Smart default
                                  derives 8 MiB..512 MiB; explicit 0 unlimited.
  NEVAARIZE_BUFFER_MAX_TOTAL_BYTES Aggregate buffer capacity limit. Smart
                                  default derives 8 MiB..512 MiB; explicit 0 unlimited.
  NEVAARIZE_HARNESS_MAX_LINE_BYTES Harness line frame limit. Smart default
                                  derives 64 KiB..16 MiB; explicit 0 unlimited.
  NEVAARIZE_HARNESS_MAX_JOBS      Initial harness concurrent job cap. Smart
                                  default derives 8..256 from CPU; explicit 0 unlimited.
  NEVAARIZE_WORKER_MEMORY_BYTES   Child RLIMIT_AS limit; smart default derives
                                  64 MiB..4 GiB from memory headroom; explicit 0 disables.
  NEVAARIZE_WORKER_NOFILE         Child RLIMIT_NOFILE limit; default 256.
  NEVAARIZE_WORKER_FSIZE_BYTES    Child RLIMIT_FSIZE limit; default 67108864.
  NEVAARIZE_WORKER_MAX_PROCESSES  Child RLIMIT_NPROC limit; default 256.
  NEVAARIZE_JOB_API_*             Durable job store limits: MAX_CONCURRENT
                                  (derived from CPU), MAX_QUEUE (derived from
                                  async capacity), DEFAULT_TIMEOUT_MS (30000),
                                  MAX_TIMEOUT_MS (300000), MAX_OUTPUT_BYTES
                                  (1048576), MAX_SCRIPT_BYTES (262144),
                                  CANCEL_GRACE_MS (1000), and
                                  CHILD_CAPABILITY_MASK (0).
  NEVAARIZE_ORCHESTRATOR_MAX_JOBS Open orchestrator job cap; smart default
                                  derives 8..256 from CPU budget, 0 unlimited
                                  except NEVAARIZE_MAX_HANDLES.
  NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL Explicit opt-in for unsandboxed external
                                  executables outside the current executable;
                                  only 1 allows; disabled by default.
  NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES Per-stream captured output ceiling;
                                  default 1048576; non-positive restores default.
  NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS Default per-job timeout; default 0,
                                  negative treated as 0.
  NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS Default cancel grace before SIGKILL;
                                  default 1000; negative restores default.

HTTP AND RESOLVER
-----------------
  NEVAARIZE_HTTP_BIND_ADDR              Server bind address. Default 0.0.0.0.
  NEVAARIZE_HTTP_MAX_HEADER_BYTES       Request/response header limit (0 unlimited). Default 65536.
  NEVAARIZE_HTTP_MAX_BODY_BYTES         Request body limit. Smart default derives
                                        1 MiB..16 MiB; explicit 0 unlimited.
  NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET     Aggregate active request body byte budget.
                                        Smart default derives 1 MiB..512 MiB;
                                        explicit 0 unlimited; excess gets 503.
  NEVAARIZE_HTTP_MAX_RESPONSE_BYTES     Client response body limit. Smart default
                                        derives 1 MiB..16 MiB; explicit 0 unlimited.
  NEVAARIZE_HTTP_READ_TIMEOUT_MS        Server read deadline (0 disabled). Default 5000.
  NEVAARIZE_HTTP_WRITE_TIMEOUT_MS       Server write deadline (0 disabled). Default 5000.
  NEVAARIZE_HTTP_TIMEOUT_MS             Client total request timeout. Default 5000.
  NEVAARIZE_HTTP_MAX_CONNECTIONS        Active connection cap. Smart default
                                        derives 64..16384 from memory and CPU;
                                        explicit 0 unlimited; excess gets 503.
  NEVAARIZE_HTTP_WORKERS                HTTP worker count (0 automatic). Smart
                                        default derives 2..32 from CPU and stack
                                        memory reserve.
  NEVAARIZE_HTTP_KEEPALIVE_MAX_REQUESTS Server requests per keep-alive connection. Default 1000.
  NEVAARIZE_HTTP_CLIENT_KEEPALIVE       Client connection reuse (0 disables). Default enabled.
  NEVAARIZE_HTTP_CLIENT_MAX_IDLE        Idle client sockets per thread (0 disables; max 64). Default 4.
  NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS Idle pooled socket expiry (0 disables; max 300000). Default 30000.
  NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS    Requests per pooled client connection (0 unlimited). Default 1000.
  NEVAARIZE_HOSTS_FILE                  Resolver hosts file override (default /etc/hosts).
  NEVAARIZE_RESOLV_CONF                 Resolver configuration path override.
  NEVAARIZE_DNS_PORT                    Resolver DNS port override.
  NEVAARIZE_DNS_TIMEOUT_MS              Resolver DNS timeout override.

DOCUMENTATION
-------------
  NEVAARIZE_DOCS_DIR
      Explicit docs root used by 'nevaarize docs module <name>'. When unset,
      docs/stdlib is discovered relative to the binary or current directory.
      When set to a missing directory, embedded module summaries are printed.

SANDBOX RUNNER VARIABLES
------------------------
scripts/test.sh reads CONTAINER_RESOURCE_PERCENT (default 50), BUILD_JOBS,
CONTAINER_MIN_CPU_BUDGET (default 0.5), CONTAINER_MIN_MEM_BUDGET_MB (default
768), NEVAARIZE_TEST_IMAGE (explicit Docker image override), and
SANDBOX_SECCOMP_UNCONFINED=1 only for TSan runs needing relaxed seccomp.
)NVA_DOC";
}

std::string_view testing() {
    return R"NVA_DOC(TESTING AND VERIFICATION
===========================
All builds, tests, benchmarks, and fuzzing execute inside the resource-capped
Docker sandbox via ./scripts/test.sh. The runner samples /proc/stat and
MemAvailable at launch, caps containers at 50 percent of currently free host
CPU and RAM, enforces a swap limit equal to memory, and refuses to start below
safety floors.

SANDBOX COMMAND REFERENCE
-------------------------
  ./scripts/test.sh all                  build release + golden/negative/torture,
                                         docs, installer, backlog, validator, orchestrator gates
  ./scripts/test.sh build                dependency policy + release build
  ./scripts/test.sh clean-build          clean baseline release build
  ./scripts/test.sh shell                interactive bash inside sandbox
  ./scripts/test.sh run <script.nva>     execute one script inside sandbox
  ./scripts/test.sh docs                 terminal docs CLI, canonical pages, language hygiene
  ./scripts/test.sh hygiene              English-only prose, em dash, and emoji hygiene scan
  ./scripts/test.sh installer            curl installer progress bar, build/install checks
  ./scripts/test.sh backlog              reconciled 245-case algorithm backlog audit
  ./scripts/test.sh sandbox              monotonic capability and process sandbox checks
  ./scripts/test.sh stdlib               sync/crypto/JSON/time/atomic-IO expansion + property checks
  ./scripts/test.sh resources            realtime cgroup/host resource budget and behavior checks
  ./scripts/test.sh performance          strict-default and opt-in benchmark contract checks
  ./scripts/test.sh packaging            deterministic release archive, checksum, and extraction checks
  ./scripts/test.sh lsp                  Language Server Protocol diagnostics, hover, completion checks
  ./scripts/test.sh product              durable /v1/jobs product API end-to-end checks
  ./scripts/test.sh validator            lexer/parser/grammar regression fixtures
  ./scripts/test.sh orchestrator         supervisor lifecycle/policy/parity suite
  ./scripts/test.sh stability            clustered engine stability proof
  ./scripts/test.sh adequacy             computational adequacy suite (100/100)
  ./scripts/test.sh backend              HTTP/backend hardening gate
  ./scripts/test.sh invariants           mechanical GC/codegen/bridge/handle audits
  ./scripts/test.sh contract             --verify-jit parity, invariants, adversarial
  ./scripts/test.sh adversarial          boundary matrix across modes
  ./scripts/test.sh resolver             dependency-free resolver tests
  ./scripts/test.sh failure-injection    low-memory/fault injection gates
  ./scripts/test.sh diff [N] [seed]      differential randomized programs
  ./scripts/test.sh fuzz [seconds]       libFuzzer frontend/JIT/JSON runs
  ./scripts/test.sh tsan-suite           TSan async/sync/HTTP/resolver gate
  ./scripts/test.sh examples-stress      all examples under STRESS_GC
  ./scripts/test.sh examples-valgrind    example corpus under Valgrind
  ./scripts/test.sh verify               full multi-layer pipeline
  ./scripts/test.sh help                 list every command and variant flag

Sanitizer/debug variants include build-asan, asan, asan-suite, build-ubsan,
ubsan-suite, build-tsan, tsan, tsan-suite, build-stress-gc, stress-gc,
valgrind, debug, golden, negative, torture, and resolver.

TEST SUITES
-----------
  tests/golden/       positive programs with exact expected output
  tests/negative/     invalid or runtime-error contracts with expected diagnostics
  tests/torture/      loops, recursion, async, GC, numeric boundaries, scoping
  tests/validator/    43 deterministic valid/invalid syntax and semantic fixtures
  tests/diagnostics/  18 source-located bounded runtime diagnostic checks
  tests/orchestrator/ 17 lifecycle, signal, timeout, policy, capability, parity checks
  tests/adequacy/     weighted computational adequacy and universality witnesses
  tests/differential/ seeded differential runner across JIT/no-opt/evaluator/IR
  tests/stability/    134 clustered checks plus soak and fault-injection helpers
  tests/concurrency/  ThreadSanitizer async/sync/HTTP/resolver checks
  tests/backend/      32 HTTP/client/framing/keep-alive, lifecycle, log, metric, crypto checks
  tests/backend/      16 HTTP streaming, Unix listener, middleware, params, cookie, multipart checks
  tests/invariants/   GC bridges, longjmp error paths, handle checks, soundness model
  tests/fuzz/         libFuzzer targets, full-grammar matrix, JSON pointer/patch hooks
  tests/docs/         terminal docs CLI coverage and English-only language hygiene
  tests/installer/    curl installer archive build/install/smoke/docs checks
  tests/backlog/      245-case algorithm backlog completion and execution audit
  tests/sandbox/      monotonic masks, env scrub, no_new_privs, rlimit parity checks
  tests/stdlib/       sync locks/waitgroups, AEAD/SHA-512/HKDF, JSON pointer/patch, property oracle, ISO-8601, atomic IO
  tests/resources/    22 realtime cgroup/host resource budget, override, admission, and stale checks
  tests/performance/  strict-default and opt-in benchmark contract checks
  tests/packaging/    deterministic release archive, checksum, layout, extraction checks
  tests/lsp/          framed JSON-RPC diagnostics, hover, completion, lifecycle checks
  tests/product/      durable /v1/jobs service auth, queue, cancel, restart suite
  tests/policy/       strict dependency guard self-tests

CURRENT VERIFY EVIDENCE
-----------------------
The full pipeline verifies:
- dependency policy and static release binary linkage;
- golden/negative/torture across release, stress-GC, ASan/LSan, UBSan;
- terminal docs CLI, module references, search, aliases, fallbacks: 68/68;
- English-only language hygiene, em dash removal, fixture self-test: 3/3;
- curl installer progress bar, archive build/install/smoke/docs checks: 31/31;
- algorithm backlog audit: 5/5 checks, 245/245 targets exit 0 with zero [FAIL];
- capability and process sandbox: 9/9 checks across JIT/no-opt/evaluator;
- stdlib expansion: 10/10 checks for sync locks/waitgroups, ChaCha20-Poly1305 AEAD, SHA-512/HKDF/base64url, RFC 6901 pointer, RFC 7396 merge patch, ISO-8601 time, atomic IO;
- JSON property oracle: 2/2 checks over 136 pointer cases and 75 merge cases across JIT/no-opt/evaluator;
- performance benchmark contract: 2/2 checks for strict-default and opt-in category metric validation;
- release packaging: 9/9 checks for archive/checksum/manifest metadata, extraction smoke/docs, deterministic rebuild, version override, and wiring;
- LSP server: 11/11 core and 14/14 extended checks for framing, capabilities, diagnostics, incremental sync, imports, hover, completion, navigation, symbols, signatures, semantic tokens, code actions, and shutdown/exit;
- formatter: 8/8 deterministic, idempotent, parse-equivalent formatting and check-mode checks;
- regex: 5/5 bounded pattern validation, match, find, replace-all, budget, and mode parity checks;
- debug tooling: 15/15 DAP breakpoint, stepping, stack, scope, variable, profiler, and disassembler checks;
- durable /v1/jobs product API: 35/35 end-to-end service checks;
- HTTP extensions: 16/16 checks for streaming, SSE, Unix listener, middleware, params, cookies, multipart, and retained boundaries;
- diagnostics 18/18, validator 43/43, and orchestrator 17/17 checks;
- adequacy 100/100 and engine stability 134/134;
- backend 32/32, differential 10000/10000, failure injection 10/10 + ASan 4/4;
- TSan 6/6, source-size audit for decomposed core units, GC bridge audit 89 guarded entrypoints, longjmp audit 332 raise
  sites, runtime handle audit 105 invariants, soundness model 47 states,
  182 transitions, 318 invariants;
- fuzz targets, Valgrind leak checks, resolver, adversarial matrix, and
  1748/1748 examples across release, stress-GC, ASan/LSan, and UBSan.

ADDING TESTS
------------
- Prefer deterministic fixtures with explicit expected markers. Avoid wall-clock
  ordering, PIDs, and scheduler-dependent output in parity tests.
- Negative and golden .nva files support header directives consumed by
  tests/runner.py such as EXPECT_EXIT, EXPECT_CONTAINS, EXPECT_ERR_CONTAINS,
  EXPECT_NOT_CONTAINS, TIMEOUT, and EXPECT_EXACT_OUT.
- Validator fixtures live under tests/validator/fixtures/{valid,invalid} with
  VALIDATOR_* directives describing expected grammar/runtime exits and messages.
- Add new stdlib gates as focused Python runners, wire them into scripts/test.sh
  commands and the verify pipeline, then run targeted gates before full verify.
- Never use mock theater: assertions must exercise real lexer/parser/grammar,
  JIT, evaluator, or stdlib behavior.

DEBUG AND FAULT INJECTION
-------------------------
  ./scripts/test.sh asan <script.nva>
  ./scripts/test.sh valgrind <script.nva>
  ./scripts/test.sh shell   then run make debug inside the sandbox
  ASan/UBSan/TSan/STRESS_GC builds are produced by make targets inside sandbox.
  NEVAARIZE_FAIL_ALLOC_AT is debug-only and swept by failure-injection tests.
)NVA_DOC";
}

std::string_view internals() {
    return R"NVA_DOC(INTERNALS AND ARCHITECTURE
=========================
Nevaarize is a direct AST-to-x86-64 JIT compiler with a native reference
evaluator, precise mark-sweep GC, and a C++26 standard library bridged into
JIT-compiled code.

SOURCE MAP
----------
  core/include/          lexer.hpp, parser.hpp, ast.hpp, value.hpp, grammar.hpp,
                         evaluator.hpp, jit.hpp, gc.hpp, runtime_policy.hpp,
                         docs.hpp, and stdlib headers
  core/src/              lexer.cpp, parser.cpp, grammar*.cpp, evaluator.cpp,
                         main.cpp, repl.cpp, value.cpp, simd.cpp, tensor.cpp,
                         irGenerator.cpp, optimizer.cpp, codeGen.cpp, docs*.cpp
  core/src/jit/          jit_compiler.cpp, jit_expr.cpp, jit_stmt.cpp,
                         jit_runtime.cpp, jit_stdlib_bridge.cpp,
                         jit_system_bridge.cpp, jit_crypto_bridge.cpp,
                         jit_json_parser.cpp, jit_orchestrator_bridge.cpp
  core/stdlib/include/   Public headers for 19 native modules
  core/stdlib/src/       Native runtime implementations and bridges
  docs/spec/             Grammar, type system, concurrency specs
  docs/stdlib/           Per-module contracts and examples
  docs/internals/        Runtime contract, stability, soundness, backend, JIT
  tests/                 Automated verification suites and fixtures

FRONTEND
--------
Lexer scans UTF-8 source into tokens with line/column tracking, strict string
escape and control-character rules, malformed numeric literal rejection,
No-Underscore diagnostics, and terminal-safe escaping for non-printable bytes.
Parser is recursive descent with precedence layering, parse-depth limit,
statement terminator validation, duplicate parameter/field detection, and
structured diagnostics. GrammarChecker runs naming, semantic, and performance
passes, resolves imports relative to source files, loads imported modules
recursively, validates stdlib module/method metadata, and emits rule IDs.

JIT ENGINE
----------
The JIT compiles AST nodes directly into an executable memory buffer obtained
through mmap/mprotect. It uses dual-word value/type slots, register allocation
for GPR/XMM values, flat AST indexing, constant hoisting, loop peepholes,
native calls to C++ runtime helpers, and hardware trap recovery with setjmp/
longjmp boundaries. --jit-no-opt disables specializations; --ir-opt exercises
AST -> IRModule -> Optimizer; --verify-jit checks metadata and byte-for-byte
output parity across optimized JIT, no-opt JIT, and the reference evaluator.

GC AND SAFETY
-------------
Mark-sweep collector with 64-bit headers, typed tracing for strings, arrays,
maps, structs, closures, and tasks, precise frame slot maps and safepoint
register snapshots, explicit RootHandle/RootSet guards, and deferred collection
through JITExecutionGuard. Async workers use thread-local GC arenas and
cycle-safe argument/result cloning. Mechanical audits verify GC bridges,
longjmp error path cleanup, fail-closed runtime handles, and a semi-formal
soundness model.

EVALUATOR ORACLE
----------------
The reference AST evaluator is a native C++26 implementation independent of
machine-code generation. It mirrors JIT observable behavior for differential
and parity tests, including stdlib calls, async tasks, conversions, containers,
exceptions, imports, and capabilities. Differences between evaluator and JIT
are treated as engine bugs and are caught by differential, stability, and
--verify-jit gates.

RUNTIME POLICY AND BRIDGES
--------------------------
core/include/runtime_policy.hpp centralizes configurable limits. Native bridges
expose stdlib functionality to JIT code using C ABI functions and explicit
error propagation; the grammar validator registry and evaluator dispatch must
stay in sync with every module method. See docs/internals/runtime-contract.md,
docs/internals/stability-contract.md, docs/internals/soundness-model.md,
docs/internals/jit-architecture.md, docs/internals/no-external-extensions.md,
and docs/internals/backend-guide.md.

NO EXTERNAL EXTENSIONS
----------------------
Nevaarize does not expose a foreign native extension ABI, dlopen plugin loader,
or external C-extension surface. Build drivers, protocol clients, caches, custom
allocators, and low-level libraries in pure .nva using import stdlib baremetal
as bm together with G005/G006 static types. This preserves the single static
zero-dependency binary, minimal RSS, ABI stability, and airtight sandboxing.
)NVA_DOC";
}

std::string_view development() {
    return R"NVA_DOC(DEVELOPMENT WORKFLOW
===================
This section describes how to contribute safely to the Nevaarize repository.

TASK-DRIVEN WORKFLOW
--------------------
- All work is tracked in tasks/NNN-slug.md with tasks/CURRENT.md as the active
  pointer. Use the workspace task-helper.sh (or the task-orchestration skill
  script) to create, start, inspect, and complete tasks.
- Work stays inside the active task scope. Decompose multi-step features into
  acceptance criteria checkboxes inside one task instead of creating fragmented
  file-by-file tasks.
- Commit in small atomic steps immediately after each verified unit using
  messages that reference the task (for example 'fix(lexer): ... (refs task-168)')
  and close the task with '(closes task-NNN)'.
- Work on the devv branch; configure git identity locally only (git config
  --local user.name/user.email). Do not configure global identity. Do not create
  or trigger GitHub Actions workflows unless explicitly required by the user.

CODING STANDARDS
----------------
- Language: C++26 with only standard library and allowlisted POSIX/Linux
  headers. No external libraries, package manifests, vendored code, or dynamic
  loading.
- Files: single-responsibility files with clear domain names; avoid catch-all
  util files and keep files compact and focused.
- Runtime: fail closed on malformed inputs/handles/states, preserve strict
  IEEE-754 defaults, avoid silent fallbacks, and protect GC roots/longjmp paths.
- Documentation: English, technical, accurate, zero emojis, zero em dashes.
  Update terminal docs, root README, docs/stdlib, docs/spec, and internals as
  applicable.
- Build/test: every build and test runs inside the Docker sandbox through
  scripts/test.sh. Host root must stay untouched.

ADDING OR CHANGING A STDLIB MODULE
----------------------------------
1. Runtime header/source in core/stdlib/include and core/stdlib/src. Add
   runtime_policy limits under core/include/runtime_policy.hpp when needed.
2. Wire the reference evaluator in core/src/evaluator.cpp (evalStdlibCall).
3. Add JIT bridge declarations in core/include/jit_internal.hpp, bridge
   implementations in core/src/jit/*.cpp, and dispatch in core/src/jit/jit_expr.cpp.
4. Register the module and its case-insensitive method names in
   core/src/grammar_registry.cpp, and update tests/validator fixtures for
   valid metadata and unknown-method rejection.
5. Add deterministic runtime tests (tests/<feature>/run_*.py or golden/negative
   fixtures) covering success, errors, malformed handles, boundaries, and mode
   parity across JIT, --jit-no-opt, and --eval-oracle.
6. Update docs/stdlib/<module>.md, docs/stdlib/README.md, root README, and
   embedded terminal docs in core/src/docs_modules.cpp and docs topics.
7. Wire the test command into scripts/test.sh, run targeted gates, then full
   ./scripts/test.sh verify, and record evidence before closing the task.

DEBUGGING TOOLS
---------------
- ./bin/nevaarize -grammar file.nva or directory/   static validation
- ./bin/nevaarize --jit-no-opt script.nva          conservative JIT baseline
- ./bin/nevaarize --eval-oracle script.nva         reference evaluator
- ./bin/nevaarize --ir-opt script.nva              IR optimizer path
- ./bin/nevaarize --verify-jit script.nva          three-mode parity report
- ./scripts/test.sh shell                          interactive sandbox shell
- make debug / asan / ubsan / stress-gc targets inside sandbox
- valgrind and sanitizer commands via scripts/test.sh

DOCUMENTATION SURFACES
----------------------
- Terminal guide: nevaarize docs [topic|module|search|all] (source in
  core/src/docs*.cpp; tests in tests/docs/).
- Root README.md: project overview, quick start, CLI, language, stdlib,
  verification, architecture, documentation map.
- docs/spec/: formal grammar, types, concurrency.
- docs/stdlib/: 19 per-module references plus README resource policy.
- docs/SECURITY.md: canonical threat model, trust boundaries, residual risks,
  deployment checklist, and verification mapping; linked from the security
  terminal topic.
- docs/internals/: runtime contract, JIT architecture, stability, soundness,
  backend guide, dependency policy, verification status.
- docs/INSTALLATION.md: full installer, PATH, manual build, uninstall, and
  troubleshooting tutorial.
- docs/RELEASE.md: deterministic local release packaging, archive layout,
  manifest/checksum verification, reproducibility, and Makefile package target.
- docs/EDITORS.md: editor integration and `nevaarize lsp` protocol capabilities,
  diagnostics, hover, completion, and framed stdio examples.
- docs/PRODUCT_HARNESS.md and products/services/jobApi/service.nva: durable /v1/jobs
  API architecture, endpoints, configuration, persistence, and deployment.
- tests/backlog/todo/planned-uncompleted-work/: historical 245-case algorithm backlog, now
  reconciled complete and verified by tests/backlog/run_backlog_audit.py.
- docs/mddocs/ and docs/pages/: getting started and static website pages.
Keep counts, module lists, commands, and environment tables synchronized across
all surfaces.
)NVA_DOC";
}

std::string_view examples() {
    return R"NVA_DOC(EXAMPLES AND SAMPLES
======================
Nevaarize ships with 1748 .nva example files. The entire corpus is exercised by
scripts/test.sh verify under release, stress-GC, ASan/LSan, and UBSan, plus
Valgrind checks for deterministic examples.

CORPUS LAYOUT
-------------
  examples/algorithm/       15 files  sorting, searching, math, geometry, DP
  examples/backend/          1 file   resilient HTTP service fixture
  examples/benchmarks/       1 file   benchmark suite
  examples/harness/          2 files  headless JSON harness and workers
  examples/modules/          6 files  multi-file import system demo
  examples/pointers/       120 files  smart hybrid pointers, borrows, baremetal W^X
  examples/richcodesample/ 1225 files  broad algorithm and systems samples
  examples/stdlibtest/       4 files  CSV, JSON, string, and Claw stdlib tests
  examples/typed/          362 files  opt-in static typing examples
  examples/*.nva            12 files  basics, async, maps, exceptions, SIMD
  total                   1748 files

RUNNING EXAMPLES
----------------
  ./scripts/test.sh run examples/basics.nva
  ./scripts/test.sh examples-stress
  ./scripts/test.sh examples-valgrind
  bash examples/runExamples.sh
  bash examples/runExamples.sh --help

Run examples inside the Docker sandbox. Report output is written to
examples/verification_report.txt by the example runner; restore/ignore generated
changes when it is not intended as part of a commit.

NOTABLE EXAMPLES
----------------
  examples/basics.nva                  language basics and print output
  examples/modules/main.nva             relative imports and module exports
  examples/richcodesample/             1,219 independent algorithm samples
  examples/backend/resilientService.nva HTTP service lifecycle example
  examples/harness/echoHarness.nva      JSON line protocol harness
  examples/stdlibtest/stdCsv/           CSV parsing and formatting
  examples/stdlibtest/stdJson/          JSON parse/stringify tests
  examples/stdlibtest/stdString/        string tests
  examples/stdlibtest/stdClaw/          HTML crawling and selection

WRITING EXAMPLES
----------------
- Use camelCase identifiers with no underscores.
- Keep top-level code deterministic; avoid printing PIDs, wall-clock values, or
  scheduler order when running under --verify-jit.
- Prefer local imports relative to the file's directory.
- End self-checking examples with explicit [PASS] or [FAIL] markers and exit
  non-zero on failure where appropriate.
- Validate with ./bin/nevaarize -grammar and test inside the sandbox.
)NVA_DOC";
}

std::string_view troubleshooting() {
    return R"NVA_DOC(TROUBLESHOOTING AND DIAGNOSTICS
================================
This guide maps common diagnostics to concrete fixes.

LEXER AND PARSER ERRORS
-----------------------
Underscore '_' is not allowed in identifiers (No-Underscore Policy)
    Rename every identifier to camelCase (variables, functions, parameters,
    fields, aliases, loop variables); struct types use PascalCase. One clean
    lexer error is emitted per offending identifier.

Invalid escape sequence '\\x' in string literal
    Only \n \t \r \\ \" \' \0 are allowed. Use valid escapes or split
    concatenation. Raw control characters and raw newlines inside strings are
    rejected; terminal diagnostics escape unsafe bytes as byte 0xHH.

Invalid floating point number / Invalid numeric literal
    1. requires digits after the dot, exponents require digits (1e3, 2.5E-1),
    and numeric literals cannot have alphabetic suffixes (12abc).

Unexpected token after return/throw/import statement
    End the statement with newline or semicolon. return is valid only inside a
    function. struct fields need commas, newlines, or semicolons; duplicate
    params and fields are rejected.

Expected '}' after block / Expected ')' after parameters
    Check unmatched braces/parentheses. if/elif/while/for conditions must be
    wrapped in parentheses.

SEMANTIC AND VALIDATOR DIAGNOSTICS
----------------------------------
Unknown stdlib module 'name'
    Import one of the 19 supported modules: ai, async, buffer, claw, crypto,
    csv, harness, http, io, json, math, net, orchestrator, regex, simd, string, sync,
    system, time.

Unknown stdlib method 'X' on module 'm'
    Use documented method names. Run 'nevaarize docs module m' and check the
    validator metadata in core/src/grammar_registry.cpp. Runtime JIT/evaluator
    paths also reject unknown methods.

Unknown stdlib member / Undefined function 'm.fn' in imported module
    Check the spelling and the exported functions/structs of the imported file.
    Imported structs are constructed by unprefixed struct name; struct
    constructor calls through alias.member are not valid.

Imported file not found / Circular import / Imported file has syntax errors
    Imports resolve relative to the importing file's directory, not the current
    working directory (except stdin/fuzz inputs). Use paths relative to that
    file; inspect imported diagnostics prefixed with the file path. Break import
    cycles between local modules.

Variable 'x' used before assignment / Undefined function 'f' / Undefined variable
    Assign/declare before use. Function bodies may reference top-level variables
    declared later in the same file (forward globals are accepted), but top-level
    use before assignment is rejected. Check function and struct declarations and
    duplicate names/aliases.

Duplicate import alias / duplicate function / duplicate struct / duplicate field
    Use unique aliases and declarations. Imported aliases are exposed to the
    importing file; keep one canonical alias per module/file.

RUNTIME ERRORS AND LIMITS
-------------------------
Division by zero / Signed integer division overflow
    Guard divisors and handle INT64_MIN / -1 cases; runtime raises deterministic
    arithmetic errors.

Maximum call stack depth / parse depth / resource limit errors
    Reduce recursion or nesting, or raise the relevant policy limit through its
    NEVAARIZE_* environment variable when safe. Check buffers, JSON sizes, HTTP
    limits, handles, and orchestrator job caps.

Capability-denied operations return sentinel values
    The process starts with capability mask 15 or the NEVAARIZE_CAPABILITY_MASK
    startup ceiling. Capability reduction is monotonic: setCapabilities(15)
    after dropping bits cannot restore them. Restart the process with a higher
    startup mask, or grant per-job bits with orchestrator.setCapabilities()
    from a parent that still holds them. Orchestrator create/start need bits
    1+2; setCwd needs 1; setEnv needs 8.

JIT PARITY FAILURES
-------------------
--verify-jit reports first differing byte offset when optimized JIT, no-opt JIT,
or evaluator disagree. Make the program deterministic (no PIDs, timestamps,
random output without a fixed seed, or concurrent print ordering), reproduce
with --jit-no-opt and --eval-oracle individually, then inspect the printed
values and map key ordering. Report engine parity defects with the failing
script reduced to a minimal case.

INSTALLER AND INSTALLATION ISSUES
---------------------------------
- Quick install command:
  curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash
  Use -fsSL with a single f. See docs/INSTALLATION.md for all options.
- 404 while downloading the installer or archive: check --ref and --repo; the
  default branch is main and the default repo is gtkrshnaaa/nevaarize.
- No C++26 compiler found or C++26 mode unavailable: install Clang 18+ or
  GCC 14+, or pass --compiler /path/to/clang++.
- Install directory is not writable: use --install-dir "$HOME/.local/bin".
- nevaarize not found after install: add $HOME/.local/bin to PATH and open a
  new shell. The installer prints the exact export line.
- Child process does not see an inherited secret environment variable: this is
  intentional environment scrubbing. Pass required variables explicitly with
  orchestrator.setEnv before start; NEVAARIZE_CAPABILITY_MASK is reserved.
- Re-run the installer to update; remove the installed binary to uninstall.
- The installer shows a clean progress bar and hides compiler output unless the
  build fails; failures print only the last 20 build log lines.

SANDBOX AND BUILD ISSUES
------------------------
- The sandbox refuses to start when free CPU is below 0.5 cores budget or free
  RAM is below the 768 MB memory budget; close heavy local processes or adjust
  CONTAINER_MIN_* only when appropriate.
- If the dedicated image is unavailable, scripts/test.sh can fall back to a
  cached image or NEVAARIZE_TEST_IMAGE. Network-offline fallback is automatic
  when archive.ubuntu.com is unreachable.
- Fuzz runs can create root-owned directories tests/fuzz/corpus_*; remove them
  inside ./scripts/test.sh shell rather than modifying host root permissions.
- If docs module pages are not found, run from the repository root or set
  NEVAARIZE_DOCS_DIR=/path/to/nevaarize/docs. Embedded summaries still work.

USEFUL COMMANDS
---------------
  ./bin/nevaarize -grammar file.nva
  ./bin/nevaarize --eval-oracle file.nva
  ./bin/nevaarize --jit-no-opt file.nva
  ./bin/nevaarize --verify-jit file.nva
  ./scripts/test.sh validator
  ./scripts/test.sh orchestrator
  ./scripts/test.sh stability
  ./scripts/test.sh verify
  nevaarize docs search <keyword>
  nevaarize docs troubleshooting
)NVA_DOC";
}

std::string_view aot() {
    return R"NVA_DOC(
AOT ELF64 COMPILER (nevaarize build)
====================================

Nevaarize compiles .nva programs directly into standalone, zero-engine static
Linux x86-64 ET_EXEC ELF64 binaries without gcc, clang, ld, as, or libc.

USAGE
-----
  nevaarize build app.nva -o app
  nevaarize build app.nva -to app
  nevaarize build app.nva -o app --json-diagnostics

DESIGN
------
- Zero embedded Nevaarize engine (no lexer, parser, JIT, or GC runtime).
- Static RX PT_LOAD code + RO data and 16 KB zero-initialized RW BSS (0x600000).
- Direct Linux x86-64 syscalls (read, write, openat, close, unlink, mmap,
  munmap, pipe2, fork, dup2, execve, wait4, socket, setsockopt, bind, listen,
  accept, getsockname, clock_gettime, nanosleep, getrandom, epoll, eventfd2,
  sched_getaffinity, clone, futex, io_uring_setup, rt_sigaction, exit_group).
- Unsupported constructs fail closed with error[aot.unsupported] instead of
  silently bundling the JIT runtime.

DIAGNOSTICS & FAULT HANDLING (v0.12.0)
-------------------------------------
- Source-fidelity compile errors: inlineImportedModules tracks the originating
  module path per AST node, and TrueAotEmitter tracks the last visited line and
  column so failures report file:line:col instead of falling back to root:0:0.
- Machine-readable output: pass --json-diagnostics to nevaarize build for
  structured BuildDiagnostic JSON suitable for editors and AI agents.
- Runtime fault handler: _start installs async-signal-safe rt_sigaction handlers
  for SIGILL (4), SIGABRT (6), SIGFPE (8), and SIGSEGV (11). On a fatal signal,
  the binary writes {"level":"fatal","runtime":"aot","signal":<n>,"exit":<128+n>}
  to stderr using stack memory only and exits with 128 + signal.

VERIFIED COVERAGE
-----------------
- examples/ corpus: 1,748 / 1,748 compile (FAIL_CLOSED=0, ICE=0), incl. 120/120 examples/pointers/.
- tests/aot/runAotTests.nva: 64 / 64 AOT-vs-JIT runtime parity checks PASS.
- Core stdlib coverage: 21 / 23 modules have core lowering in True AOT (edit and codegen are JIT/evaluator).
- Core language: int (decimal and 0x... hex literals), SSE2 float, bool, void, nil,
  string ("...", '...', """...""", '''...''', r"...", r'...', r"""...""", r'''...''',
  and f-strings f"..."/f'...' /f"""..."""/f'''...'''), array (incl. 2D element kinds,
  slicing, negative indexing, spread [...a]), map (incl. map literal value element kinds,
  m.get(key, default), spread {...m}), struct (per-struct field offsets/kinds
  and return-type tracking), tuple, tagged enum, result<T, E>, T?, smart hybrid
  pointers (*T, &T, &x, *p, *p = val), compound assignment (+=, -=, *=, /=, %=),
  in/not in membership, ternary (cond ? a : b), chained comparisons (a < b < c),
  default parameter values, array/map destructuring ([a, b], {k, v}),
  stdinLines() builtin, arrow lambdas (x => expr) with arr.map/arr.filter,
  try/catch/finally/throw (incl. rethrow finally), >6 param ABI, module globals
  in RW BSS (no shadowing), and recursive IMPORT_FILE.
- AOT freestanding helpers: baremetal.mmapExec/protectRx/protectRw/munmapExec,
  baremetal.callFn0..callFn4 (W^X guarded), baremetal.zeroRegion/writeBytes/readBytes,
  baremetal.arenaMark(), baremetal.arenaReset(mark),
  baremetal.ioUringSetup(entries), baremetal.ioUringSupported(),
  http.parseRequest, http.Route (compiled function pointers), http.dispatch,
  http.Listen/Use/Next (epoll + HTTP/1.1 keep-alive + SO_REUSEPORT),
  http.ListenAsync/Stop, crypto.SHA1/Base64Encode/HexDecode,
  websocket RFC 6455 dynamic wsAccept handshake,
  ai.GELU/SiLU/Softmax/LeakyReLU/RandU, and claw.CrawlFile inner HTML text.

TRUE AOT VS JIT-ONLY MATRIX
---------------------------
- True AOT native ELF64:
  * Core language, structs, enums, result<T, E>, T?, try/catch/throw
  * epoll HTTP/1.1 server (keep-alive, SO_REUSEPORT), basic TCP net sockets
  * WebSocket RFC 6455 framing + dynamic wsAccept (SHA-1 + Base64)
  * lock mutexes/atomics/CAS, SHA-1/Hex/Base64/ConstantTimeEqual/randomBytes
  * Core json, csv, string, math, time, io (incl. AppendFile), system, simd
  * Core buffer, regex, task, orchestrator, harness, claw, baremetal, ai
- JIT-only today (fails closed with error[aot.unsupported] in nevaarize build):
  * TLS 1.3 handshake/AES-128-GCM and HTTP/2 HPACK multiplexing
  * Modern crypto: Ed25519, P-256, X25519, ChaCha20-Poly1305
  * Full backtracking regex engine features
  * Preemptive OS-thread task worker pool scheduling
  * Subprocess pipe streaming in orchestrator
  * Neural network backpropagation and .nmod persistence
  * Full CSS descendant selectors in claw

SEE ALSO
--------
  docs/spec/aot.md
  docs/pages/aot.html
  nevaarize docs aot --json
  nevaarize docs module websocket
  nevaarize docs module task
  nevaarize docs module lock
)NVA_DOC";
}

} // namespace nevaarize::docs::detail
