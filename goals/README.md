# Persistent Goals

This directory is the long-lived goal registry for Nevaarize. `tasks/` records individual execution work; `goals/` records outcomes that must stay true and must be re-verified over time.

## Goal Lifecycle

Allowed status values:

- `planned`: goal is defined but implementation has not started.
- `active`: goal is being implemented or awaits its next task.
- `achieved`: every completion criterion has passed verification.
- `regressed`: a previously achieved goal failed a subsequent verification.
- `repairing`: a repair task is active for a regression.
- `retired`: goal is intentionally no longer maintained, with a reason recorded in its timeline.

A goal may only move to `achieved` when all acceptance criteria are checked and verification evidence is present. A goal that fails after being achieved must not erase its earlier achievement. Append a regression entry, set status to `regressed` or `repairing`, create a repair task, and record the repair start time. When the repair is verified, append a completion entry with the fix commit and updated evidence, then restore `achieved`.

## File Layout

- `goals/INDEX.md`: summary table for every goal.
- `goals/G<three digits>-<slug>.md`: one file per goal.
- `goals/G001-exhaustive-cross-language-benchmark-matrix.md`: achieved baseline benchmark matrix goal.
- `goals/G002-win-all-g001-benchmark-categories.md`: achieved goal that wins every G001 category with production-grade checksum integrity.
- `goals/G003-close-orchestration-and-platform-audit-gaps.md`: achieved goal that closed every finding from the 2026-12-24 orchestration and platform audit without violating the absolute development principles.
- `goals/G004-production-grade-isolated-platform.md`: achieved goal that delivered the production-grade isolated platform with re-proven performance supremacy, native OS sandboxing, TLS, HTTP/2, WebSocket, durable state, production tooling, observability, and signed releases.
- `goals/G005-optional-static-typed-mode.md`: planned goal to add optional static typed mode as an owner-approved additive improvement on the existing dynamic language path.
- `goals/G006-expand-static-type-system.md`: achieved goal expanding the static type system with `void`/`nil`/nullable `T?`, `result<T, E>`, sized primitives, tuples, and tagged enums.
- `goals/G007-native-linux-scripting-and-automation-stdlib.md`: achieved goal adding zero-dependency Linux scripting, template, CLI, and subprocess ergonomics.
- `goals/G008-baremetal-linux-stdlib.md`: planned goal adding zero-dependency Linux x86-64 `baremetal` standard library for virtual memory, CPU affinity, kernel events, and zero-copy I/O.

## Metadata Schema

Each goal file begins with frontmatter containing:

- `id`: unique identifier such as `G001`.
- `title`: human-readable goal title.
- `status`: one of the allowed status values.
- `priority`: `critical`, `high`, `medium`, or `low`.
- `created_at`: ISO 8601 timestamp with timezone offset.
- `achieved_at`: ISO 8601 timestamp or `null`.
- `last_verified_at`: ISO 8601 timestamp or `null`.
- `verify`: verification command string.
- `task`: active or repair task number, or `null` when no task is open.

Example:

```yaml
---
id: G001
title: Exhaustive cross-language benchmark matrix (300+ categories)
status: active
priority: critical
created_at: 2026-12-23T08:34:25+07:00
achieved_at: null
last_verified_at: null
verify: "./scripts/test.sh goals && ./scripts/test.sh benchmarks"
task: null
---
```

## Timeline Rules

Every goal has a `## Timeline` section. Each entry uses this format:

```markdown
- 2026-12-23T08:34:25+07:00: goal created and registered in INDEX.md.
```

Timeline entries are append-only. Never delete or rewrite an earlier entry, including entries that recorded a regression or repair. Timestamps must be ISO 8601 with timezone and must not move backward.

## Verification Evidence

A goal moving to `achieved` must include a `## Verification Evidence` section with:

- `Command:` line naming the verification command.
- `Commit:` line naming the evidence commit.
- `Result:` line summarizing the verified outcome.
- `Task:` line naming the completed task.

A regressed or repairing goal must name an existing repair task file under `tasks/`.

## Checks

Run the goals audit with:

```bash
./scripts/test.sh goals
```

The audit is also wired into `./scripts/test.sh all` and `./scripts/test.sh verify`. It validates frontmatter, statuses, timestamps, timeline chronology, evidence requirements, repair task references, INDEX synchronization, and append-only timeline preservation against git HEAD when available.

All repository files in this folder are written in English and remain free of em dashes and emojis.
