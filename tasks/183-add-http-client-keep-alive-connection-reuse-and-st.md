---
id: "183"
title: "Add HTTP client keep-alive connection reuse and strict response framing"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add HTTP client keep-alive connection reuse and strict response framing

## Description
Implement bounded HTTP/1.1 client keep-alive connection reuse and strict incremental response framing so the built-in client supports production transport reuse without request-smuggling or malformed-framing weaknesses. Add configurable idle pool limits, stale-connection safety, new backend regression checks, and update HTTP, backend, resource-policy, and embedded documentation.

## Acceptance Criteria
- [x] HTTP client reuses healthy idle connections per thread keyed by host and port, parses exact Content-Length/chunked/bodyless framing without reading until EOF for reusable responses, and returns connections to a bounded pool only when protocol and `Connection` semantics permit reuse
- [x] `NEVAARIZE_HTTP_CLIENT_KEEPALIVE` (default enabled), `NEVAARIZE_HTTP_CLIENT_MAX_IDLE` (default `4`, capped `64`), `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS` (default `30000`, capped `300000`), and `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` (default `1000`) are enforced and documented
- [x] Response parser rejects conflicting `Transfer-Encoding` and `Content-Length`, duplicate `Content-Length`, unsupported transfer codings, oversized response headers using `NEVAARIZE_HTTP_MAX_HEADER_BYTES`, malformed status lines/headers, truncated bodies, and unexpected trailing bytes; stale pooled sockets are discarded and retried once only for idempotent methods
- [x] Backend tests verify connection reuse across repeated requests (`accepted` stays 1 while `completed` increases), disabled pooling, strict framing rejections, timeout behavior, and existing chunked/size-limit behavior
- [x] Docs (`docs/stdlib/http.md`, `docs/stdlib/README.md`, `docs/internals/backend-guide.md`, README, embedded terminal docs), HTTP roadmap status, and test counts are updated; language hygiene stays green
- [x] Targeted suites, backend gate, invariants, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `core/stdlib/include/http_client_pool.hpp` and `core/stdlib/src/http_client_pool.cpp` implement a bounded thread-local idle connection pool keyed by normalized host and port, with idle expiry, stale socket health checks, bounded capacity eviction, and descriptor cleanup on thread exit.
- `core/stdlib/src/http_client.cpp` now supports incremental strict response parsing for `Content-Length`, chunked, and bodyless responses; rejects conflicting `Transfer-Encoding`/`Content-Length`, duplicate `Content-Length`, unsupported transfer codings, malformed status lines or headers, oversized response headers, truncated bodies, and unexpected trailing bytes; pools only protocol-reusable connections; and retries stale pooled failures once only for idempotent methods.
- `core/include/runtime_policy.hpp` provides `NEVAARIZE_HTTP_CLIENT_KEEPALIVE`, `NEVAARIZE_HTTP_CLIENT_MAX_IDLE`, `NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS`, and `NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS` bounds with documented defaults and caps.
- `tests/backend/run_backend_tests.py` passes `32/32` checks, adding reuse (`accepted=1`, `completed=5`), keep-alive disable (`accepted=5`), stale pooled connection recovery, conflicting response framing rejection, malformed/truncated response rejection, and response header size limit checks.
- Targeted checks: `./scripts/test.sh backend` passed `32/32`; `./scripts/test.sh docs` passed docs `68/68` and hygiene `3/3`; `run_language_hygiene.py` passed `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `32/32`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- Connection pool helpers are isolated in `core/stdlib/include/http_client_pool.hpp` and `core/stdlib/src/http_client_pool.cpp`; the thread-local pool closes idle descriptors on thread exit.
- TLS remains intentionally outside the runtime boundary and is terminated at the reverse proxy.
- No external dependencies are introduced; all POSIX/Linux headers must remain within the dependency policy allowlist.
