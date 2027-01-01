---
id: "187"
title: "Document security trust boundaries and expand negative product security tests"
type: "feature"
status: "done"
created_at: "2026-12-19"
updated_at: "2026-12-19"
---

# [Feature] Document security trust boundaries and expand negative product security tests

## Description
Publish a canonical security model document covering trust boundaries, residual risks, intentional external boundaries (reverse-proxy TLS, sidecar adapters, outer systemd/container isolation), deployment checklist, and verification mapping; expand the durable `/v1/jobs` product suite with negative security checks for invalid credentials, credential echo suppression, request ID regeneration, script size enforcement, path traversal rejection, and log secret leakage.

## Acceptance Criteria
- [x] `docs/SECURITY.md` defines supported target scope, trust boundaries and assets (runtime/compiler, network edge, process/job execution, secrets, supply chain, cryptography), explicit non-goals and residual risks, deployment checklist, and test-suite verification mapping
- [x] README, docs/internals/README.md, docs/internals/backend-guide.md, docs/PRODUCT_HARNESS.md, docs/internals/testing-and-hardening-plan.md, and embedded terminal security docs link or summarize the canonical security model; backend-guide readiness probes use `/healthz` and `/readyz`
- [x] `tests/product/run_job_api_tests.py` adds real HTTP negative checks: invalid bearer token rejected with no credential echo, oversized request ID regenerated in the error envelope, script over `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES` rejected as `invalid_script`, encoded path traversal job ID returns `not_found`, and service stdout/stderr contain no configured token; suite reaches `33/33`
- [x] Existing docs-suite repository documentation check requires `docs/SECURITY.md` with mandatory boundary sections and README/internal links; counts updated across README, PRODUCT_HARNESS, backend-guide, internals plan, and embedded docs
- [x] Targeted product, docs, and hygiene suites plus full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `docs/SECURITY.md` publishes the canonical five-section security model: scope and assets, trust boundaries and controls (runtime/compiler, HTTP edge, process/job execution, secrets, build/supply chain, cryptography), explicit non-goals and residual risks (reverse-proxy TLS, sidecar adapters, outer systemd/container isolation, verification limits, host side channels), deployment checklist, and verification mapping with current test counts.
- Documentation links and summaries updated across `README.md`, `docs/internals/README.md`, `docs/internals/backend-guide.md`, `docs/PRODUCT_HARNESS.md`, `docs/internals/testing-and-hardening-plan.md`, and embedded terminal security/docs surfaces in `core/src/docs_platform.cpp`; backend-guide readiness probes corrected to `/healthz` and `/readyz`.
- `tests/product/run_job_api_tests.py` passes `33/33` real HTTP checks, adding invalid bearer token rejection without credential echo, oversized request ID regeneration with matching envelope ID, `NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES` enforcement returning `invalid_script`, encoded path traversal rejection returning `not_found`, and token-free stdout/log verification.
- `tests/docs/run_docs_tests.py` repository documentation check enforces the presence of `docs/SECURITY.md`, all five mandatory section headings, links from README, backend guide, product harness, and internals index, plus embedded security-topic reference while keeping the docs suite at `68/68`.
- Targeted checks: `./scripts/test.sh product` passed `33/33`; `./scripts/test.sh docs` passed docs `68/68` and language hygiene `3/3`; `python3 tests/docs/run_language_hygiene.py` passed `3/3`; `python3 -m py_compile` passed for changed test scripts.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, packaging `9/9`, lsp `11/11`, product `33/33`, adequacy `100/100`, stability `118/118`, backend `32/32`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- This task documents real boundaries rather than claiming TLS or database drivers inside the zero-dependency runtime; the product service must remain fail-closed for negative security inputs.
- Language hygiene rules apply: English only, zero em dashes, zero emoji-like code points.
