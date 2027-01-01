---
id: "176"
title: "Add durable job API and reference product harness"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add durable job API and reference product harness

## Description
Add the first production-shaped harness product layer: a native durable job store exposed through the `harness` module (`jobStoreInit`, `jobStoreSubmit`, `jobStoreGet`, `jobStoreList`, `jobStoreCancel`, `jobStoreHealth`), backed by `orchestrator` worker processes with per-job capability masks, persisted job state files, idempotency keys, bounded queues, and process restart recovery. Add a reference Nevaarize HTTP service under `services/jobApi/service.nva` exposing authenticated `/v1/jobs` endpoints, health/readiness/metrics, and idempotency/cancellation. Add end-to-end tests, docs tutorial, and full verification wiring.

## Acceptance Criteria
- [x] `JobStore` persists job records and scripts under a configured store directory with atomic fsync+rename writes, reloads jobs after restart, marks interrupted running jobs failed/lost, and requeues queued jobs
- [x] `harness` gains `jobStoreInit(directory)`, `jobStoreSubmit(script, idempotencyKey, timeoutMs)`, `jobStoreGet(id)`, `jobStoreList(limit, offset)`, `jobStoreCancel(id, graceMs)`, and `jobStoreHealth()` with thread-safe background worker execution through `orchestrator`, bounded concurrency/queue/script/output/timeouts, default child capability mask 0, idempotency replay, and deterministic JSON responses
- [x] Reference service `services/jobApi/service.nva` exposes `GET /healthz`, `GET /readyz`, `GET /metrics`, `POST /v1/jobs`, `GET /v1/jobs`, `GET /v1/jobs/<id>`, and `DELETE /v1/jobs/<id>` with constant-time bearer/API-key auth, request IDs, stable JSON error envelopes, idempotency header handling, overload/validation status codes, and graceful signal shutdown; HTTP router supports wildcard suffix routes (`*`) for path parameters
- [x] End-to-end `tests/product/run_job_api_tests.py` starts the real service inside the resource-capped Docker sandbox, verifies auth/errors/create/poll/list/idempotency/cancel/output/queue durability across restart/metrics/health/graceful shutdown, and is wired into `scripts/test.sh product`, `all`, `verify`, and `help`
- [x] Docs (`docs/PRODUCT_HARNESS.md`, README, backend guide, stdlib docs, embedded terminal docs, verification plan) document the job store contract, API endpoints, env configuration, durability, and deployment boundary
- [x] Product/sandbox/docs/validator/orchestrator/harness suites and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `tests/product/run_job_api_tests.py`: `28/28` checks passed against the real service in the Docker sandbox, covering startup/port handshake, public health/readiness, auth errors and request ID echo, API-key and bearer auth, validation errors, durable interrupted-job marking, queued-job restart resumption, `202` creation and `Location`, bounded queue `429`, queued/running cancellation, capability-zero worker execution, idempotency replay, job detail/list pagination, Prometheus metrics, graceful SIGTERM shutdown, and persisted job/output recovery across service restart.
- `./scripts/test.sh sandbox`: `8/8`; validator `42/42`; orchestrator `17/17`; docs `68/68`; harness suite passed; adequacy `100/100`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `26/26`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.

## Context / Notes
- New native files: `core/stdlib/include/job_store.hpp`, `core/stdlib/src/job_store.cpp`, `core/stdlib/src/job_store_io.cpp`
- Service directory: `services/jobApi/`
- Product tests: `tests/product/run_job_api_tests.py`
- Keep 18 stdlib module count by exposing durable job methods through `harness` rather than adding a 19th module
- Use `orchestrator` with child mask 0 by default (`NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK`) and existing scrubbed environment/process sandbox
