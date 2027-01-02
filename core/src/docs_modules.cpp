#include "docs_internal.hpp"

namespace nevaarize::docs::detail {

namespace {

const ModuleDoc kModules[] = {
    {
        "ai",
        "Deep learning models, tensors, layers, losses, optimizers, and tensor math",
        R"NVA_DOC(MODULE: ai
==========
Import: import stdlib ai as nn

The ai module provides tensor creation and elementwise math, matrix operations,
neural network layers and training helpers, model serialization, and token
sampling. Model and tensor operations perform shape validation and raise
catchable runtime errors on invalid shapes or handles. Loading and saving model
files require filesystem read/write capability bits (1 and 2).

Common groups:
- Tensor creation: Zeros, Ones, Full, RandN, RandU, Shape, Flatten, OneHot
- Math: Add, Sub, Mul, Div, Scale, Sum, Mean, Max, Min, Argmax, Argmin, Dot,
  MatMul, Transpose, Norm-like and optimizer helpers
- Activations: ReLU, LeakyReLU, GELU, SiLU, Sigmoid, Tanh, Softmax
- Losses: MSELoss (alias mse), L1Loss (alias l1), BCELoss (alias bce),
  CrossEntropyLoss (alias crossentropy), HuberLoss
- Models: Sequential, Linear, Layer, Dropout, LayerNorm, Embedding, train,
  predict, saveModel, loadModel, getModelInfo, numLayers
- Training: SGDUpdate, AdamUpdate, ClipGradNorm, XavierInit, HeInit
- Sampling: TopK, SampleToken then predict for inference

Registered method names (case-insensitive):
adamupdate add argmax argmin bce bceloss clipgradnorm crossentropy
crossentropyloss div dot dropout embedding flatten full gelu getmodelinfo
heinit huberloss l1 l1loss layer layernorm leakyrelu linear loadmodel matmul
max mean min mse mseloss mul numlayers onehot ones predict randn randu relu
sampletoken savemodel scale sequential sgdupdate shape sigmoid silu softmax sub
sum tanh topk train transpose xavierinit zeros

Example:
  import stdlib ai as nn
  a = nn.Zeros(2, 2)
  b = nn.Ones(2, 2)
  c = nn.Add(a, b)
  print(nn.Shape(c))
)NVA_DOC"
    },
    {
        "task",
        "Task handle inspection, awaiting, and explicit task registry release",
        R"NVA_DOC(MODULE: task
============
Import: import stdlib task as t

Async functions return lightweight task handles in the shared worker
thread pool. The async module adds helper operations on task handles and works
with the language 'await' operator. Task handles are type tag 10. Use free(task)
to release registry entries for tasks that are not consumed by await (for
example fire-and-forget tasks in loops); awaiting a task consumes its result and
releases its registry entry. Worker exceptions are captured in the task and
re-thrown at await time.

Methods:
- spawn(callable, args...): submit a callable task and return a task handle in JIT
- await(task): wait for completion and return the result, propagating errors
- status(task): return "pending" while running, "ready" when complete, or
  "invalid" for a non-task/unknown handle
- isTask(value): return 1 when the value is a live task handle, otherwise 0
- free(task): release a task registry entry without awaiting it

Registered method names (case-insensitive):
await free istask spawn status

Example:
  import stdlib task as a
  async function doubleValue(x) { return x * 2 }
  task = doubleValue(21)
  print(a.status(task))
  print(await task)
  print(a.isTask(task))
  a.free(task)
)NVA_DOC"
    },
    {
        "baremetal",
        "Linux x86-64 virtual memory, typed raw regions, CPU affinity, kernel events, and zero-copy I/O",
        R"NVA_DOC(MODULE: baremetal
=================
Import: import stdlib baremetal as bm

Zero-dependency Linux x86-64 standard library for handle-based virtual memory,
bounds/alignment-checked typed raw region access, CPU/scheduler introspection,
kernel event file descriptors, and zero-copy I/O. Privileged/mutating calls are
capability-gated (CAP_FS_READ/CAP_FS_WRITE), W^X (PROT_WRITE | PROT_EXEC) is
rejected, and all handles are cleaned up on shutdown or via munmap/closeFd.

Methods:
- Virtual memory: mmap(size, prot), munmap(h), mprotect(h, prot), madvise(h, adv),
  mmapExec(size), protectRx(h), protectRw(h), munmapExec(h),
  callFn0(h), callFn1(h, a0), callFn2(h, a0, a1), callFn3(h, a0, a1, a2),
  callFn4(h, a0, a1, a2, a3),
  memfdCreate(name), regionSize(h), zeroRegion(h), fillRegion(h, off, len, byte),
  copyRegion(dst, dstOff, src, srcOff, len), writeBytes(h, off, data),
  readBytes(h, off, len)
- Typed accessors: readByte/writeByte, readI32/writeI32, readU32/writeU32,
  readU64/writeU64, readI64/writeI64, readF32/writeF32, readF64/writeF64
- CPU/kernel: pageSize, cpuCount, cpuCacheLine, numaNodes, getAffinity,
  setAffinity(cpus), yieldCpu, monotonicNs, monotonicRawNs, realtimeNs,
  sleepNs(ns), getRlimit(res), setRlimit(res, soft, hard), lastErrno, errnoName
- Events/zero-copy: eventfd, eventfdWrite, eventfdRead, timerfd, timerfdDrain,
  signalfd, epollCreate, epollCtl, epollWait, pipePair, writeFd, readFd,
  sendfile, splice, ftruncateFd, lseekFd, closeFd, activeRegions, activeFds

Registered method names (case-insensitive):
activefds activeregions callfn0 callfn1 callfn2 callfn3 callfn4 closefd
copyregion cpucacheline cpucount epollcreate epollctl epollwait errnoname
eventfd eventfdread eventfdwrite fillregion ftruncatefd getaffinity getrlimit
lasterrno lseekfd madvise memfdcreate mmap mmapexec monotonicns monotonicrawns
mprotect munmap munmapexec numanodes pagesize pipepair protectrw protectrx
readbyte readbytes readf32 readf64 readfd readi32 readi64 readu32 readu64
realtimens regionsize sendfile setaffinity setrlimit signalfd sleepns splice
timerfd timerfddrain writebyte writebytes writef32 writef64 writefd writei32
writei64 writeu32 writeu64 yieldcpu zeroregion

Example:
  import stdlib baremetal as bm
  h = bm.mmap(bm.pageSize(), 3)
  bm.writeI32(h, 0, 2026)
  print(bm.readI32(h, 0))
  bm.munmap(h)
)NVA_DOC"
    },
    {
        "buffer",
        "Mutable byte buffers with capacity control and explicit release",
        R"NVA_DOC(MODULE: buffer
==============
Import: import stdlib buffer as b

Mutable byte buffer handles with amortized linear append, explicit capacity
reservation, UTF-8 append helpers, and deterministic release. Handles are
opaque positive integers (not GC-managed). Release them with free(handle).
Limits: NEVAARIZE_BUFFER_MAX_BYTES per buffer and
NEVAARIZE_BUFFER_MAX_TOTAL_BYTES aggregate reserved capacity.

Methods:
- create(initialCapacity) / free(handle) / clear(handle) / reserve(handle, n)
- append(handle, text), appendInt(handle, value), appendChar(handle, codepoint),
  appendLine(handle), appendSpaces(handle, count)
- length(handle), capacity(handle), getByte(handle, index), toString(handle)
- activeCount()

Registered method names (case-insensitive):
activecount append appendchar appendint appendline appendspaces capacity clear
create free getbyte length reserve tostring

Example:
  import stdlib buffer as b
  h = b.create(64)
  b.append(h, "items=")
  b.appendInt(h, 42)
  print(b.toString(h), b.length(h))
  b.free(h)
)NVA_DOC"
    },
    {
        "claw",
        "HTML crawling, CSS-like selection, and CSV/JSON extraction",
        R"NVA_DOC(MODULE: claw
============
Import: import stdlib claw as claw

HTML parsing, element selection, and structured export. CrawlFile requires
filesystem read capability (1); SaveCSV and SaveJSON require write capability
(2). Select accepts tag, class, and id selectors and returns an internal DOM
collection.

Methods:
- CrawlFile(path): parse HTML file from disk into a DOM collection
- CrawlString(html): parse an in-memory HTML string
- Select(elements, selector): query matching elements
- SaveCSV(path, elements): export extracted records as CSV
- SaveJSON(path, elements): export extracted records as JSON

Registered method names (case-insensitive):
crawlfile crawlstring savecsv savejson select

Example:
  import stdlib claw as claw
  dom = claw.CrawlString("<div class='item'>A</div>")
  items = claw.Select(dom, ".item")
  print(len(items))
)NVA_DOC"
    },
    {
        "crypto",
        "Secure random bytes, SHA-256/512, HMAC, PBKDF2, HKDF, ChaCha20-Poly1305 AEAD, base64/base64url, constant-time equality",
        R"NVA_DOC(MODULE: crypto
==============
Import: import stdlib crypto as c

Dependency-free cryptography primitives implemented over Linux getrandom/
/dev/urandom and pure C++26 algorithms. Malformed encodings and invalid
lengths/iterations raise catchable runtime errors.

Methods:
- RandomBytes(length): binary-safe random bytes, length 0..1048576
- SHA256(data) / SHA256Hex(data): raw and lowercase-hex SHA-256
- SHA512(data) / SHA512Hex(data): raw 64-byte and lowercase-hex SHA-512
- HMACSHA256 / HMACSHA256Hex and HMACSHA512 / HMACSHA512Hex (RFC 2104)
- PBKDF2HMACSHA256 and PBKDF2HMACSHA512 raw/hex variants (iterations
  1..2000000, derived length 0..1024)
- HKDFSHA256(ikm, salt, info, length): RFC 5869 extract-and-expand SHA-256
  key derivation, output length 0..1024 bytes, empty salt = 32 zero bytes
- ConstantTimeEqual(a, b): compare token/MAC bytes without data-dependent exits
- ChaCha20Poly1305Encrypt(key, nonce, plaintext, aad): RFC 8439 AEAD;
  32-byte key, 12-byte nonce, <=16 MiB plaintext, <=1 MiB AAD, returns
  ciphertext || 16-byte tag
- ChaCha20Poly1305Decrypt(key, nonce, ciphertextAndTag, aad): constant-time
  tag verification then decryption; tamper/wrong-key/wrong-AAD raises
  catchable runtime error; never reuse a key/nonce pair
- HexEncode(data) / HexDecode(text)
- Base64Encode(data) / Base64Decode(text): strict canonical padded base64
- Base64UrlEncode(data) / Base64UrlDecode(text): strict unpadded canonical
  RFC 4648 Section 5 base64url; decode rejects padding, +, /, non-canonical bits
- X25519Public(privateKey) / X25519Shared(privateKey, peerPublicKey):
  constant-time Curve25519 key agreement, 32-byte keys
- P256Public(privateKey) / P256Sign(privateKey, message) /
  P256Verify(publicKey, message, derSignature): P-256 ECDSA with SHA-256
- Ed25519Public(seed) / Ed25519Sign(seed, message) /
  Ed25519Verify(publicKey, message, signature): RFC 8032 Ed25519
- X509Verify(leafDer, rootDer, hostname, unixTime): bounded DER chain,
  hostname, validity, basic-constraint, key-usage, and signature validation
- Constant-time secret comparisons; malformed DER and key lengths fail closed

Registered method names (case-insensitive):
base64decode base64encode base64urldecode base64urlencode
chacha20poly1305decrypt chacha20poly1305encrypt constanttimeequal ed25519public
ed25519sign ed25519verify hexdecode hexencode hkdfsha256 hmacsha256
hmacsha256hex hmacsha512 hmacsha512hex p256public p256sign p256verify
pbkdf2hmacsha256 pbkdf2hmacsha256hex pbkdf2hmacsha512 pbkdf2hmacsha512hex
randombytes sha256 sha256hex sha512 sha512hex x25519public x25519shared
x509verify

Example:
  import stdlib crypto as c
  token = c.HexEncode(c.RandomBytes(16))
  digest = c.SHA256Hex("payload")
  print(len(token), len(digest))
)NVA_DOC"
    },
    {
        "csv",
        "RFC 4180 CSV parsing, serialization, and file helpers",
        R"NVA_DOC(MODULE: csv
===========
Import: import stdlib csv as csv

CSV parsing and formatting with quoted fields, embedded commas/newlines, and
bounded behavior. ParseCSV requires filesystem read capability (1); write/save
operations require write capability (2). Paths resolve relative to the source
file directory.

Methods:
- ParseCSV(path): parse a CSV file into a 2D array of strings
- ParseCSVString(text): parse an in-memory CSV string
- WriteCSV(path, rows) / WriteFile(path, rows) / SaveCSV(path, rows):
  serialize rows to disk

Registered method names (case-insensitive):
parsecsv parsecsvstring savecsv writecsv writefile

Example:
  import stdlib csv as csv
  rows = csv.ParseCSVString("id,name\n1,Ada\n")
  print(rows[1][1])
)NVA_DOC"
    },
    {
        "harness",
        "Headless JSON transport, capabilities, metrics, logs, jobs, sessions, workers",
        R"NVA_DOC(MODULE: harness
===============
Import: import stdlib harness as h

Transport and operational primitives for headless JSON services and worker
processes. stdout is reserved for protocol frames; stderr receives logs and
metrics helpers. The capability mask is monotonic: NEVAARIZE_CAPABILITY_MASK
sets the startup ceiling, setCapabilities can only clear bits, and worker
children inherit the effective mask through NEVAARIZE_CAPABILITY_MASK.

Methods:
- Line transport: readLine, eof, lastLineTruncated, writeLine, write, flush
- Logging: log, logEvent(level, message, fields)
- Metrics: metricAdd, metricSet, metricGet, metricRender, metricReset,
  bytesRead, bytesWritten, linesRead, resetMetrics
- Tracing: traceStart(name), traceEnd(spanId, status), traceParent(header),
  traceCurrent(), traceRender(), traceReset() record bounded W3C traceparent
  spans propagated by HTTP, TLS, HTTP/2, WebSocket, orchestrator, job API, and
  durable stores
- Unix transport: listenUnix(path), acceptUnix(), closeUnix()
- Capabilities/env: env(name), setCapabilities(mask) (monotonic clear-only),
  capabilities()
- Jobs/sessions: jobOpen(id), jobClose(id), jobCancel(id), jobIsCancelled(id),
  jobActiveCount(), setMaxJobs(n), sessionOpen(id), sessionClose(id),
  sessionExists(id), sessionCount()
- Worker isolation: runWorker(scriptPath, input, timeoutMs) returns a map with
  exitCode, timedOut, stdout, and stderr. Requires read capability; child runs
  /proc/self/exe with scrubbed environment, inherited monotonic mask,
  PR_SET_NO_NEW_PRIVS, disabled dumpability, umask 077, zero core dumps, closed
  extra descriptors, bounded CPU/memory/file-size/file-descriptor/process
  rlimits, and process-group timeout kill.
- Durable job store: jobStoreInit(directory), jobStoreSubmit(script,
  idempotencyKey, timeoutMs), jobStoreGet(id), jobStoreList(limit, offset),
  jobStoreCancel(id, graceMs), and jobStoreHealth() return deterministic JSON
  envelopes. Jobs persist atomically with fsync+rename under the store
  directory, run in background child processes with default capability mask 0,
  enforce bounded concurrency/queue/script/output/timeouts, and recover across
  service restart (interrupted running jobs become failed/service_restarted;
  queued jobs resume). Requires filesystem read+write capabilities.
- Durable WAL store: storeOpen(root), storeClose(handle), storeSync(handle),
  storeCompact(handle), storeStats(handle), storeLastError(), cacheSet/Get/Delete
  with TTL, sessionSet/Get/Delete, and queuePush/Claim/LastClaimId/Ack/Nack with
  visibility timeout, checksummed records, crash recovery, and compaction.

Registered method names (case-insensitive):
acceptunix bytesread byteswritten cachedelete cacheget cacheset capabilities
closeunix env eof flush jobactivecount jobcancel jobclose jobiscancelled jobopen
jobstorecancel jobstoreget jobstorehealth jobstoreinit jobstorelist
jobstoresubmit lastlinetruncated linesread listenunix log logevent metricadd
metricget metricrender metricreset metricset queueack queueclaim queuelastclaimid
queuenack queuepush readline resetmetrics runworker sessionclose sessioncount
sessiondelete sessionexists sessionget sessionopen sessionset setcapabilities
setmaxjobs storeclose storecompact storelasterror storeopen storestats storesync
tracecurrent traceend traceparent tracerender tracereset tracestart write
writeline

Limits: NEVAARIZE_HARNESS_MAX_LINE_BYTES, NEVAARIZE_HARNESS_MAX_JOBS,
NEVAARIZE_MAX_HANDLES, NEVAARIZE_WORKER_MEMORY_BYTES (default 512 MiB),
NEVAARIZE_WORKER_NOFILE (256), NEVAARIZE_WORKER_FSIZE_BYTES (64 MiB),
NEVAARIZE_WORKER_MAX_PROCESSES (256), NEVAARIZE_JOB_API_MAX_CONCURRENT (4),
NEVAARIZE_JOB_API_MAX_QUEUE (64), NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS
(30000), NEVAARIZE_JOB_API_MAX_TIMEOUT_MS (300000), NEVAARIZE_JOB_API_MAX_OUTPUT_BYTES
(1048576), NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES (262144),
NEVAARIZE_JOB_API_CANCEL_GRACE_MS (1000), and
NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK (0).
)NVA_DOC"
    },
    {
        "http",
        "HTTP/1.1 server, routes, bounded keep-alive client, request/response helpers, stats",
        R"NVA_DOC(MODULE: http
============
Import: import stdlib http as http

Hardened HTTP/1.1 server and bounded keep-alive client. Network operations
require capability bit 4 (NET). The server does not implement TLS; use an audited
reverse proxy at the edge. Defaults are intentionally bounded and configurable
via NEVAARIZE_HTTP_* environment variables.

Server methods:
- Server(port): create a server handle (port 0 chooses ephemeral)
- UnixServer(path): create a Unix-domain socket server handle
- Route(server, method, path, handler) or Route(method, path, handler);
  trailing * wildcard and :param path segments populate req["params"]
- Use(server, handler) / Next(): middleware chain with continue sentinel
- StreamStart(status, headers) / StreamWrite(handle, data) /
  StreamEvent(handle, event, data, id) / StreamEnd(handle): bounded chunked
  response streaming and SSE with write deadlines and client-abort cleanup
- Listen(server) / ListenAsync(server) / Port(server) / Stop(server) / Serve(server)
- Stats(server): snapshot map of runtime counters and limits
- Response(status, headers, body): build explicit response maps
- CookieParse(header) / CookieSerialize(name, value, attributes)
- ParseMultipart(body, contentType): bounded multipart/form-data parts
- Request(method, url, headers, body, timeoutMs): bounded HTTP client
- Parse(jsonOrHttpText) / Stringify(value): JSON helper operations
- TLS 1.3: TlsConnect(host, port, caFile, serverName, alpn),
  TlsListen(port, certFile, keyFile, alpn, bindAddr), TlsAccept(server),
  TlsRead(handle, maxBytes), TlsWrite(handle, data), TlsClose(handle),
  TlsAlpn(handle), TlsLastError()
- HTTP/2 over TLS/ALPN: H2Get(url, caFile, timeoutMs), H2Serve(port, certFile,
  keyFile, body, maxRequests, bindAddr), H2LastError()

Registered method names (case-insensitive):
cookieparse cookieserialize get h2get h2lasterror h2serve listen listenasync
next parsemultipart parse port post request response route serve server stats
streamend streamevent streamstart streamwrite stringify tlsaccept tlsalpn
tlsclose tlsconnect tlslasterror tlslisten tlsread tlswrite unixserver use

Limits and defaults: 64 KiB headers, 16 MiB request bodies, 16 MiB client
responses, 5 s server read/write deadlines, 5 s client timeout, 1024 active
connections. The client reuses bounded thread-local keep-alive sockets by
default (NEVAARIZE_HTTP_CLIENT_KEEPALIVE, MAX_IDLE, IDLE_TIMEOUT_MS,
MAX_REQUESTS), parses exact Content-Length/chunked/bodyless framing
incrementally, rejects conflicting framing and malformed responses, and retries
stale pooled sockets once only for idempotent methods. Set
NEVAARIZE_HTTP_BIND_ADDR to bind 127.0.0.1 behind a proxy. Native TLS 1.3,
HTTP/2, WebSocket, and the durable embedded store are included; HTTP/3/QUIC
and external SQL/cache/queue wire drivers remain reverse-proxy or sidecar
boundaries.

Example:
  import stdlib http as http
  server = http.Server(0)
  http.Route(server, "GET", "/ping", "pong")
  port = http.ListenAsync(server)
  print("listening", port)
  http.Stop(server)
)NVA_DOC"
    },
    {
        "io",
        "Console and binary-safe file input/output helpers",
        R"NVA_DOC(MODULE: io
==========
Import: import stdlib io as io

Terminal and file I/O helpers. File operations require capability bits 1 (read)
for ReadFile/FileExists and 2 (write) for WriteFile/AppendFile/WriteFileAtomic.
Paths resolve relative to the calling source directory. ReadFile preserves
embedded NUL bytes and arbitrary binary data.

Methods:
- Print(args...) / Println(args...): write values separated by spaces with newline
- Write(args...): write values without trailing newline
- Input(prompt): prompt and read one line from stdin
- ReadLine(): read one line from stdin
- ReadStdin(): read all available bytes from stdin until EOF (binary-safe, 64 MiB cap)
- ReadFile(path): read entire file, empty string on denial/failure
- WriteFile(path, content) / AppendFile(path, content): write/append bytes,
  returning 1 on success or 0 on failure/denial
- WriteFileAtomic(path, content): durable atomic replace using same-directory
  temp file, fsync, rename, and parent directory fsync; mode 0600; returns 1
  on success or 0 for empty/invalid path, missing parent, write failure, or
  capability denial
- FileExists(path): return 1 when readable path exists

Registered method names (case-insensitive):
appendfile fileexists input print println readfile readline write writefile
writefileatomic

Example:
  import stdlib io as io
  io.Write("hello ")
  io.Println("world")
)NVA_DOC"
    },
    {
        "json",
        "Strict RFC 8259 parser, RFC 6901 pointer and RFC 7396 merge patch, token streams",
        R"NVA_DOC(MODULE: json
============
Import: import stdlib json as j

Strict RFC 8259 JSON parsing and deterministic serialization with sorted map
keys, complete escaping, finite number formatting, byte-offset errors, and
bounded nesting. ParseJSON requires filesystem read capability (1). Limits:
NEVAARIZE_JSON_MAX_BYTES and NEVAARIZE_JSON_MAX_DEPTH (default 512).
PointerGet resolves RFC 6901 pointers with single-pass ~1/~0 decoding and
sets LastError on malformed or unresolved paths. MergePatch returns a fresh
RFC 7396 document without mutating inputs; non-string patch keys, cyclic
containers, and over-depth values raise catchable runtime errors.

Methods:
- ParseJSON(path) / ParseJSONString(text)
- Stringify(value): deterministic JSON
- StringifyCompact(value): deterministic compact RFC 8259 JSON (no spaces after ':' or ',')
- StringifyPretty(value [, indent]): indented pretty-printed JSON (default 2 spaces)
- IsValid(text) / LastError()
- PointerGet(document, pointer): RFC 6901 lookup, nil plus LastError on error
- MergePatch(target, patch): RFC 7396 recursive patch, null removes members
- ScanToken(text, offset): scan one token map with type/start/end/next/value/error
- Tokenize(text): complete token array
- StreamCreate, StreamFree, StreamReset, StreamFeed, StreamFinish,
  StreamStatus, StreamTokenCount, StreamError, StreamValue for incremental
  parsing across chunks

Registered method names (case-insensitive):
isvalid lasterror mergepatch parsejson parsejsonstring pointerget scantoken
streamcreate streamerror streamfeed streamfinish streamfree streamreset
streamstatus streamtokencount streamvalue stringify tokenize

Example:
  import stdlib json as j
  doc = j.ParseJSONString("{\"b\": 2, \"a\": [true, null]}")
  print(j.Stringify(doc))
  print(j.IsValid(j.Stringify(doc)))
)NVA_DOC"
    },
    {
        "math",
        "High-performance IEEE-754 math, special functions, number theory, stats, SIMD linalg, and FFT",
        R"NVA_DOC(MODULE: math
============
Import: import stdlib math as m

Zero-dependency, high-performance mathematical arsenal following IEEE-754
double semantics with runtime SSE2/AVX2/AVX-512 dispatch for linear algebra
kernels. Sqrt(-1.0) yields NaN. Random functions use a deterministic per-thread
xorshift PRNG state seeded with Seed(seed).

Constants: PI/Pi, Tau, E, Ln2, Ln10, Sqrt2, Inf, NaN, Eps

Methods:
- Elementary/core: Abs, Sqrt, Pow, Exp, Exp2, Expm1, Log, Log2, Log10, Log1p,
  Cbrt, Hypot, Fma, Floor, Ceil, Round, Trunc, Sign, Clamp, Lerp, CopySign
- IEEE-754 predicates: IsNaN, IsInf, IsFinite
- Trigonometry: Sin, Cos, Tan, Asin, Acos, Atan, Atan2
- Hyperbolic/special: Sinh, Cosh, Tanh, Asinh, Acosh, Atanh, Erf, Erfc,
  Gamma, Lgamma, Beta
- Number theory/combinatorics/bits: Gcd, Lcm, ModPow, ModInv, IsPrime,
  NextPrime, Factorial, Perm, Comb, Popcnt, Clz, Ctz
- Statistics: Sum, Mean, Variance, StdDev, Median, Quantile, Covariance,
  Correlation
- SIMD linear algebra: Dot, Norm, Normalize, Cross, MatMul, MatTranspose,
  Det, Solve
- Numerical/spectral: Integrate, Diff, Root, Fft, Ifft
- Extremum/PRNG: Min, Max, Seed, Random, RandomInt

Registered method names (case-insensitive):
abs acos acosh asin asinh atan atan2 atanh beta cbrt ceil clamp clz comb
copysign correlation cos cosh covariance cross ctz det diff dot e eps erf erfc
exp exp2 expm1 factorial fft floor fma gamma gcd hypot ifft inf integrate isfinite
isinf isnan isprime lcm lerp lgamma ln10 ln2 log log10 log1p log2 matmul
mattranspose max mean median min modinv modpow nan nextprime norm normalize
perm pi popcnt pow quantile random randomint root round seed sign sin sinh
solve sqrt sqrt2 stddev sum tan tanh tau trunc variance

Example:
  import stdlib math as m
  print(m.Hypot(3.0, 4.0), m.Popcnt(255), m.IsPrime(97))
  print(m.Dot([1.0, 2.0, 3.0], [4.0, 5.0, 6.0]))
)NVA_DOC"
    },
    {
        "websocket",
        "Native RFC 6455 WebSocket client and server",
        R"NVA_DOC(MODULE: websocket
=================
Import: import stdlib websocket as ws

Dedicated RFC 6455 WebSocket client and server module, cleanly separated from
stdlib http. Handles are positive integers; invalid endpoints or protocol
errors fail cleanly and report details via lastError().

Methods:
- client(host, port, path, timeoutMs) / connect(host, port, path, timeoutMs)
- listen(port, bindAddr, timeoutMs), accept(server)
- send(handle, data), sendBinary(handle, data), recv(handle, maxBytes)
- ping(handle, data), close(handle, code, reason), closeHandle(handle)
- lastOpcode(handle), lastError()

Registered method names (case-insensitive):
accept client close closehandle connect lasterror lastopcode listen ping recv
send sendbinary)NVA_DOC"
    },
    {
        "net",
        "TCP, UDP, and Unix domain sockets with capability gating",
        R"NVA_DOC(MODULE: net
===========
Import: import stdlib net as net

POSIX socket networking with built-in dependency-free hostname resolution
(numeric IPv4/IPv6, localhost, /etc/hosts, bounded UDP DNS A/AAAA queries; no
glibc NSS plugins). All network operations require capability bit 4 (NET).
Handles are positive integers; invalid/unresolvable endpoints fail cleanly.

Methods:
- TCP: tcpListen(host, port), tcpConnect(host, port), tcpAccept(listener),
  aliases listen/connect/accept
- Unix: unixListen(path), unixConnect(path), unixAccept(listener)
- Stream I/O: send(handle, data), recv(handle, maxBytes), close(handle),
  localPort(handle), setTimeout(handle, ms)
- UDP: udpBind(host, port), udpSendTo(handle, host, port, data),
  udpRecvFrom(handle, maxBytes) returns map {data, host, port}

Registered method names (case-insensitive):
accept close connect listen localport recv send settimeout tcpaccept tcpconnect
tcplisten udpbind udprecvfrom udpsendto unixaccept unixconnect unixlisten

Resolver overrides: NEVAARIZE_HOSTS_FILE, NEVAARIZE_RESOLV_CONF,
NEVAARIZE_DNS_PORT, NEVAARIZE_DNS_TIMEOUT_MS.

Example:
  import stdlib net as net
  listener = net.tcpListen("127.0.0.1", 0)
  port = net.localPort(listener)
  client = net.tcpConnect("127.0.0.1", port)
  accepted = net.tcpAccept(listener)
  net.send(client, "ping")
  print(net.recv(accepted, 16))
  net.close(accepted)
  net.close(client)
  net.close(listener)
)NVA_DOC"
    },
    {
        "orchestrator",
        "Linux x86-64 supervised process jobs, process-group signals, bounded streaming output, timeouts, cancellation tokens, and health reporting",
        R"NVA_DOC(MODULE: orchestrator
====================
Import: import stdlib orchestrator as orch

Linux x86-64 native process and job supervision using fork/execve/setpgid/
pipe2/poll/kill/waitpid. Jobs run in their own process group, receive a
scrubbed environment plus explicit overrides, use configured cwd, receive
/dev/null on stdin, and use blocking child stdout/stderr pipes with nonblocking
parent readers. Child startup applies PR_SET_NO_NEW_PRIVS, disabled dumpability,
umask 077, zero core dumps, bounded CPU/memory/file-size/file-descriptor/process
rlimits, and closed extra descriptors. By default create accepts only the
current executable; arbitrary external executables require the unsandboxed
NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1 opt-in. No background polling thread is
created; status/wait/cancel/read calls pump active jobs and I/O, enforce
timeouts, apply bound sync cancellation tokens, and reap exited children.

Lifecycle and configuration:
- create(program, args) -> handle or -1 (requires FS read+write bits 1+2;
  embedded NULs invalid; only current executable unless
  NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1 is set; subject to
  NEVAARIZE_ORCHESTRATOR_MAX_JOBS and NEVAARIZE_MAX_HANDLES)
- setCwd(handle, path) before start (requires bit 1; max 4096 bytes)
- setEnv(handle, name, value) before start (requires bit 8; scrubbed parent
  allowlist plus overrides; up to 256 overrides; no = or NUL in names;
  NEVAARIZE_CAPABILITY_MASK is reserved and rejected)
- setCapabilities(handle, mask) before start: assigns effective child mask
  mask & parentMask; returns effective mask or -1 for invalid handle/state/
  negative mask; child cannot raise the inherited mask
- setTimeout(handle, timeoutMs) before start (0 disables; clamps to 24h; default
  from NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS, default 0)
- setMaxOutputBytes(handle, maxBytes) before start (per-stream bound clamped to
  NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES, default 1048576)
- setCancelToken(handle, tokenHandle) before or during run; binds sync.cancelCreate
  token (0 unbinds). A token already set before start causes start to return 0
  and marks the job cancelled. Triggering a bound token starts graceful cancel
  using NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS (default 1000).
- start(handle) -> 1/0. Child executes PATH lookup (override-aware) before fork,
  exits 127 if exec fails and 126 on cwd/stdio setup failure.

Control and reporting:
- status(handle) / wait(handle, timeoutMs) -> status map. All pump active peer
  jobs to avoid pipe starvation; wait 0 is immediate, negative waits indefinitely,
  positive bounds only that wait call. Job timeout is configured by setTimeout.
  Unknown handles return state "invalid".
- readStdout(handle, maxBytes) / readStderr(handle, maxBytes): maxBytes <0 drains
  all buffered bytes, 0 returns empty, positive returns up to count. Excess bytes
  beyond the bound are drained/dropped and counted in outputDroppedBytes.
- signal(handle, signalNumber): send signal 1..64 to process group (fallback pid)
  for a running job. Direct signals do not mark cancelled.
- cancel(handle, graceMs): SIGTERM process group, wait up to grace (negative uses
  policy), escalate to SIGKILL; returns status map. Created jobs cancel immediately.
- close(handle): release handle; running jobs receive SIGKILL, are reaped, and
  pipes closed.
- activeCount(): unfinished open handles (created or running).
- health(): map with healthy, activeJobs, runningJobs, openJobs, maxJobs,
  maxOutputBytes, defaultTimeoutMs, shutdownGraceMs, totalStarted, totalFinished,
  totalTimedOut, totalCancelled, droppedOutputBytes.

Status map keys: handle, state, finished, running, pid, exitCode, signal, timedOut,
cancelled, outputTruncated, outputDroppedBytes, stdoutBytes, stderrBytes,
stdoutBuffered, stderrBuffered, elapsedMs, error. States: created, running,
exited, signaled, timedout (exitCode 137), cancelled, invalid.

Registered method names (case-insensitive):
activecount cancel close closestdin create health readstderr readstdout
setcapabilities setcanceltoken setcwd setenv setmaxoutputbytes settimeout
signal start status wait writestdin

Example:
  import stdlib orchestrator as orch
  import stdlib lock as syn
  token = syn.cancelCreate()
  job = orch.create("/bin/sh", ["-c", "printf ready; sleep 30"])
  orch.setCwd(job, "/tmp")
  orch.setEnv(job, "MODE", "worker")
  orch.setTimeout(job, 5000)
  orch.setMaxOutputBytes(job, 4096)
  orch.setCancelToken(job, token)
  orch.start(job)
  print(orch.wait(job, 20)["state"])
  syn.cancel(token)
  final = orch.wait(job, 2000)
  print(final["state"], final["cancelled"], orch.readStdout(job, -1))
  orch.close(job)
  syn.cancelFree(token)
)NVA_DOC"
    },
    {
        "edit",
        "Atomic surgical source file editing, line slices, and unified diffs",
        R"NVA_DOC(MODULE: edit
============
Import: import stdlib edit as ed

Atomic surgical file editing with permission preservation, CRLF/LF retention,
uniqueness guards, bounded regex replacement, and unified diff output.

Result map keys: ok (bool), changed (bool), count (int), diff (string), error (string).

Methods:
- replaceExact(path, target, replacement): atomic literal replace-all; fails if target missing
- replaceUnique(path, target, replacement): atomic replace requiring exactly 1 match
- replaceFirst(path, target, replacement): atomic replace of first match only
- replaceLast(path, target, replacement): atomic replace of last match only
- replaceNth(path, target, replacement, n): atomic 1-indexed match replace (-1 for last)
- replaceInRange(path, startLine, endLine, target, replacement): scoped literal replace
- replaceBatch(path, targets, replacements): all-or-nothing atomic multi-edit
- previewReplace(path, target, replacement): dry-run returning count and unified diff
- replaceRegex(path, pattern, replacement): atomic bounded regex replace with diff
- replaceRange(path, startLine, endLine, replacement): replace 1-indexed inclusive lines
- insertLines(path, afterLine, text): insert lines after line N (0 inserts at top)
- deleteRange(path, startLine, endLine): delete 1-indexed inclusive lines
- countLines(path): return line count or -1 on error
- findLines(path, needle): return array of {line, text} matching literal substring
- findRegexLines(path, pattern): return array of {line, text} matching bounded regex
- readLines(path, startLine, endLine): return numbered slice (endLine <= 0 reads to EOF)
- diffText(oldText, newText, label): return unified diff string
- diffFile(path, newText): return unified diff comparing file on disk against newText

Registered method names (case-insensitive):
countlines deleterange difffile difftext findlines findregexlines insertlines
previewreplace readlines replacebatch replaceexact replacefirst replaceinrange
replacelast replacenth replacerange replaceregex replaceunique

Example:
  import stdlib edit as ed
  res = ed.replaceUnique("app.nva", "oldName", "newName")
  print(res["ok"], res["count"])
  print(res["diff"])
)NVA_DOC"
    },
    {
        "codegen",
        "Universal polyglot code generation and atomic MVP scaffolding",
        R"NVA_DOC(MODULE: codegen
===============
Import: import stdlib codegen as cdg

Data-driven code generation for 20 target languages (js, ts, php, html, py,
go, rust, c, cpp, zig, bash, java, lua, nva, blade, jsx, tsx, vue, svelte, css)
plus 6 clean-code MVP presets and a safe fail-closed atomic directory tree writer.

Generated code conforms to each target language's idiomatic clean-code rules
(PSR-12 for PHP, PEP 8 for Python, gofmt tabs for Go, rustfmt style for Rust,
C++26 core conventions, ESM for JS/TS, ShellCheck-clean Bash, typed camelCase
for Nevaarize).

Methods:
- languages(): array of 20 supported language IDs
- hasLanguage(lang): return 1 if supported, else 0
- presets(): array of 6 MVP preset IDs
- module(lang, spec): emit a complete clean-code module/file
- class(lang, spec): emit class/struct/section declaration
- fn(lang, spec): emit function/method/arrow function
- ifElse(lang, spec): emit if / elif / else control flow
- match(lang, spec): emit match / switch / case dispatch
- loop(lang, spec): emit foreach or while loop
- tryCatch(lang, spec): emit try / catch / finally block
- html(node): emit escaped HTML5 DOM tree
- css(spec): emit clean CSS tokens, layers, rules, media queries, and keyframes
- project(preset, spec): return manifest map (relative path -> content)
- tree(rootDir, manifest, opts): validate paths and atomically materialize files
- remove(rootDir, targets, opts): fail-closed removal of generated files and empty parent dirs
- ephemeral(rootDir, manifest, ttlMs, opts): materialize files, hold for ttlMs, then auto-remove
- sweep(rootDir, ledger, opts): remove expired entries (expiresAtMs <= nowMs) from a ledger map
- plan(rootDir, manifest, opts): dry-run diff preview (creates, updates, skips, unchanged, diffs)
- rollback(rootDir, ledger, opts): safely undo files created by a batch (respects content check unless force: true)
- inject(path, spec, opts): idempotent sub-file structural injection (import, route, member, beforeMarker, afterMarker)
- crud(stack, entity, fields, opts): full-stack CRUD manifest generator (laravel, nextjs, go, rust, vue, svelte)

Registered method names (case-insensitive):
class crud css ephemeral fn haslanguage html ifelse inject languages loop match module plan presets project remove rollback sweep tree trycatch

Example:
  import stdlib codegen as cdg
  manifest = cdg.project("go-api", {"name": "demoApi", "entity": "Task"})
  res = cdg.tree("/tmp/demoApi", manifest, {"dryRun": true})
  print(res["ok"], res["created"])
)NVA_DOC"
    },
    {
        "regex",
        "Bounded byte-oriented regular expressions with explicit step budgets",
        R"NVA_DOC(MODULE: regex
==========
Import: import stdlib regex as rx

Bounded byte-oriented regular expression engine with explicit step budgets.
Patterns are limited to 4096 bytes and subjects to 1 MiB. Matching uses
deterministic backtracking capped at 500000 steps.

Methods:
- IsValid(pattern): 1 when the pattern compiles, otherwise 0
- IsMatch(pattern, text): 1 when any substring matches
- FullMatch(pattern, text): 1 only when the whole text matches
- Find(pattern, text): first matched substring or empty string
- ReplaceAll(pattern, text, replacement): replace non-overlapping matches;
- FindAll(pattern, text): return array of all non-overlapping matched substrings
- Split(pattern, text): split text on non-overlapping matches into string array
  $0 or $1 inserts the matched text and $$ inserts a literal dollar sign

Registered method names (case-insensitive):
find fullmatch ismatch isvalid replaceall

Example:
  import stdlib regex as rx
  print(rx.FullMatch("^a[0-9]+$", "a123"))
  print(rx.ReplaceAll("\\d+", "a1b22", "#"))
)NVA_DOC"
    },
    {
        "simd",
        "Hardware feature detection and SIMD-backed vector math helpers",
        R"NVA_DOC(MODULE: simd
============
Import: import stdlib simd as simd
The alias 'simd' is also available implicitly without an import.

SIMD helpers detect host capabilities (CPUID) and route vector operations to
AVX-512, AVX2/FMA, or scalar fallback paths. Arrays containing numeric values
also expose aggregate methods such as sum, mean, max, min, argmax, argmin, norm,
shape, dot, scale, and axpy.

Methods:
- detect(): CPU feature label string
- level(): numeric SIMD level
- add / VectorAdd, sub / VectorSub, mul / VectorMul, dot / VectorDot,
  sum / VectorSum, scale / VectorScale: vector operations on numeric arrays
- min, max: scalar reductions
- sumLoop: integer benchmark helper

Registered method names (case-insensitive):
add detect dot level max min mul scale sub sum sumloop vectoradd vectordot
vectormul vectorscale vectorsub vectorsum

Example:
  import stdlib simd as simd
  a = [1.0, 2.0, 3.0]
  b = [4.0, 5.0, 6.0]
  print(simd.detect(), simd.dot(a, b), simd.sum(a))
)NVA_DOC"
    },
    {
        "string",
        "String transforms, searching, UTF-8 code points, and zero-copy views",
        R"NVA_DOC(MODULE: string
==============
Import: import stdlib string as str
String instance methods are also available directly: text.trim(),
text.split(","), text.replace("a", "b"), text.length(), and others.

Methods:
- Case/trim: toUpperCase, toLowerCase, trim
- Search/slice: split, splitJoin, replace, replaceFirst, replaceLast, substring, contains, indexOf, lastIndexOf, count,
  startsWith, endsWith, length, byteLength, join, repeat
- Formatting/templates: format(pattern, argsArray), template(text, valuesMap)
- Bytes/code points: charAt, charCodeAt, codePointCount, codePointAt,
  fromCodePoint, isValidUtf8
- Zero-copy views: viewRoot(text), viewSlice(handle, start, length),
  viewLength(handle), viewByteAt(handle, index), viewToString(handle),
  viewFree(handle), viewActiveCount()
Views share immutable backing storage with reference-counted ownership; releasing
one view does not invalidate sibling views.

Registered method names (case-insensitive):
bytelength charat charcodeat codepointat codepointcount contains endswith
format fromcodepoint indexof isvalidutf8 join length repeat replace split
splitjoin startswith substring template tolowercase touppercase trim
viewactivecount viewbyteat viewfree viewlength viewroot viewslice viewtostring

Example:
  import stdlib string as str
  text = "  Hello, Nevaarize  "
  print(text.trim().toUpperCase())
  print(str.join(text.trim().split(" "), "|"))
  print(str.isValidUtf8(text))
)NVA_DOC"
    },
    {
        "lock",
        "Mutexes, read-write locks, wait groups, semaphores, channels, cancellation tokens, and atomics",
        R"NVA_DOC(MODULE: lock
============
Import: import stdlib lock as lck

Synchronization primitives for async and multithreaded workflows. Handles are
positive integers; invalid or closed handles fail closed. Channels transport
integers with optional backpressure; channels with capacity 0 are unbounded.
Cancellation tokens are cooperative flags consumed by orchestrator jobs and
async workflows.

Methods:
- Mutexes: mutexCreate, mutexLock, mutexUnlock, mutexFree, mutexIsLocked
- Read-write locks: rwlockCreate, rwlockLockRead, rwlockUnlockRead,
  rwlockLockWrite, rwlockUnlockWrite, rwlockFree, rwlockIsLocked; shared
  readers exclude writers and invalid/underflow unlocks return 0
- Wait groups: waitGroupCreate, waitGroupAdd(handle, delta), waitGroupDone,
  waitGroupWait, waitGroupCount, waitGroupFree; wait blocks until count is zero,
  negative/underflow adjustments fail, and free wakes waiters with 0
- Semaphores: semCreate(initial), semWait, semPost, semFree
- Channels: channelCreate(capacity), channelSend, channelRecv (blocking),
  channelTryRecv (nonblocking, -1 when empty), channelClose, channelFree,
  channelSize
- Cancellation: cancelCreate, cancel(handle), isCancelled / isset,
  cancelFree
- Atomics: atomicCreate(initial), atomicAdd, atomicGet, atomicSet,
  atomicCas(handle, expected, desired)

Registered method names (case-insensitive):
atomicadd atomiccas atomiccreate atomicget atomicset cancel cancelcreate
cancelfree channelclose channelcreate channelfree channelrecv channelsend
channelsize channeltryrecv iscancelled isset mutexcreate mutexfree
mutexislocked mutexlock mutexunlock rwlockcreate rwlockfree rwlockislocked
rwlocklockread rwlocklockwrite rwlockunlockread rwlockunlockwrite
semcreate semfree sempost semwait waitgroupadd waitgroupcount waitgroupcreate
waitgroupdone waitgroupfree waitgroupwait

Example:
  import stdlib lock as syn
  counter = syn.atomicCreate(0)
  syn.atomicAdd(counter, 5)
  print(syn.atomicGet(counter))
  token = syn.cancelCreate()
  syn.cancel(token)
  print(syn.isCancelled(token))
  syn.cancelFree(token)
)NVA_DOC"
    },
    {
        "system",
        "Binary file handles, filesystem, environment, argv, subprocess, signals",
        R"NVA_DOC(MODULE: system
==============
Import: import stdlib system as sys

System operations with capability gating: filesystem read operations need
bit 1, write operations need bit 2, environment access needs bit 8. Paths in
stdlib functions generally resolve relative to the calling source file directory.
Process execution requires both read and write capabilities. Prefer orchestrator
for long-running supervised child jobs; runProcess is a bounded synchronous call.

Methods:
- File handles: fileOpen(path, mode) (0 read, 1 write/truncate, 2 append,
  3 read/write), fileRead(handle, count), fileWrite(handle, data),
  fileSeek(handle, offset, whence), fileClose, fileFlush, fileSize(path)
- Filesystem: fileExists/exists, isDir, isFile, listDir, walk(root), glob(pattern),
  mkdir, mkdirAll, remove, removeAll, rename, copy, move, tempDir,
  tempFile(prefix), readLines(path), writeAtomic(path, content), cwd, chdir
- Paths: join(base, child), dirname, basename, ext, normalize, abs
- Environment/args: env/getEnv, setEnv, which(program), args/argv, parseArgs(argsArray),
  parseCommand(argsArray, commandSpecs), formatHelp(appName, description, commandSpecs), pid
- Process/signals: waitsignal(timeoutMs) installs SIGINT/SIGTERM/SIGHUP handlers
  and waits; runProcess(program, argsArray, input, timeoutMs) and
  capture(program, argsArray, timeoutMs) return map with exitCode, timedOut,
  stdout, stderr; exit(code) terminates process with code&0xFF

Registered method names (case-insensitive):
abs args argv basename capture chdir copy cwd dirname env exists exit ext
fileclose fileexists fileflush fileopen fileread fileseek filesize filewrite
formathelp getenv glob isdir isfile join listdir mkdir mkdirall move normalize
parseargs parsecommand pid readlines remove removeall rename runprocess setenv
tempdir tempfile waitsignal walk writeatomic

Example:
  import stdlib system as sys
  print("args:", sys.args())
  print("cwd:", sys.cwd())
  result = sys.runProcess("/bin/sh", ["-c", "printf hello"], "", 2000)
  print(result["exitCode"], result["stdout"])
)NVA_DOC"
    },
    {
        "time",
        "Monotonic and epoch clocks, ISO-8601 parsing/formatting, and thread sleep",
        R"NVA_DOC(MODULE: time
============
Import: import stdlib time as t

Clock and timing primitives. nanos()/nano() and micros() return steady_clock
monotonic timestamps in nanoseconds and microseconds; millis() returns
steady_clock monotonic milliseconds; clock() returns high_resolution_clock
seconds as a float; timestamp() returns Unix epoch seconds. sleep(ms) suspends
the current thread. format(fmt) formats the current local system time using
POSIX strftime conventions (default "%Y-%m-%d %H:%M:%S"). parseIso8601(text)
parses strict RFC 3339 UTC timestamps with optional 1..9 fractional digits and
Z/+HH:MM/-HH:MM offsets, returning UTC epoch milliseconds or -1 on invalid
input (years 1970..9999, leap-year and field validation, leap seconds rejected).
formatIso8601(epochMs) returns YYYY-MM-DDTHH:MM:SS.mmmZ or "" out of range.
Calendar part helpers year, month, day, hour, minute, second return current
local fields.

Registered method names (case-insensitive):
clock day format formatiso8601 hour micros millis minute month nano nanos
parseiso8601 second sleep timestamp year

Example:
  import stdlib time as t
  start = t.nanos()
  t.sleep(10)
  elapsed = t.nanos() - start
  print(elapsed >= 0, t.millis() > 0)
)NVA_DOC"
    },
};

} // namespace

std::span<const ModuleDoc> modules() {
    return std::span<const ModuleDoc>(kModules);
}

} // namespace nevaarize::docs::detail
