---
id: "213"
title: "Enforce explicit opt-in for external orchestrator executables"
type: "fix"
status: "done"
created_at: "2026-12-24"
updated_at: "2026-12-24"
---

# [Fix] Enforce explicit opt-in for external orchestrator executables

## Description
Make the orchestrator capability boundary fail closed for arbitrary external executables and document that capability masks are runtime gates, not OS sandboxing.

## Acceptance Criteria
- [x] Allow orchestrator creation only for the current Nevaarize executable by default
- [x] Require explicit `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` opt-in for other external binaries and mark it unsandboxed
- [x] Preserve durable job API and harness worker self-executable paths without opt-in
- [x] Add sandbox boundary regression proving external create denial while Nevaarize child capability enforcement still works
- [x] Update orchestrator, stdlib, and security documentation
- [x] Pass sandbox, orchestrator, and product suites in the resource-capped Docker sandbox

## Implementation Summary
- Added self-executable detection through `/proc/self/exe` device and inode comparison plus exact `/proc/self/exe` acceptance.
- Added strict `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` opt-in for external executables and updated test runners to set it only for explicit external-process fixtures.
- Added sandbox boundary fixture `tests/sandbox/orchestratorBoundary.nva` and stripped inherited opt-in from sandbox child environments.
- Documented runtime-only capability enforcement, unsandboxed external execution, and the opt-in variable.

## Verification Evidence
- `./scripts/test.sh sandbox` passed `9/9` checks including external opt-in boundary.
- `./scripts/test.sh orchestrator` passed `17/17` checks.
- `./scripts/test.sh product` passed `35/35` checks.
- Commit: `0fcf963`.

## Context / Notes
- Target files: `core/stdlib/src/orchestrator.cpp`, orchestrator and sandbox tests, `docs/stdlib/orchestrator.md`, `docs/stdlib/README.md`, `docs/SECURITY.md`.
- Dependencies: task-212.
