---
id: "210"
title: "Document absolute Nevaarize development principles"
type: "docs"
status: "done"
created_at: "2026-12-24"
updated_at: "2026-12-24"
---

# [Docs] Document absolute Nevaarize development principles

## Description
Document the absolute Nevaarize development principles in the internals documentation and make them prominent from the repository entry points.

## Acceptance Criteria
- [x] Create `docs/internals/development-principles.md` with the five non-negotiable principles: Linux x86-64 only, no syntax changes, highest speed and lowest resource use, zero external dependencies, and current C++ standards
- [x] Encode change control that allows only `@gtkrshnaaa` to modify the principles document through a direct manual edit
- [x] Link the principles prominently from the root `README.md`
- [x] Add the principles document to the `docs/internals/README.md` table of contents
- [x] Verify documentation hygiene and repository checks inside the resource-capped Docker sandbox

## Implementation Summary
- Added `docs/internals/development-principles.md` with the five absolute rules, primary contract links, compliance gate table, and amendment rule.
- Restricted all future rule changes to direct manual edits by `@gtkrshnaaa` and barred contributors, maintainers, and automated agents from modifying, weakening, or bypassing the document.
- Added a prominent absolute-principles callout with change-control wording to the root `README.md`.
- Added the principles link to the `docs/internals/README.md` overview and first table-of-contents entry.
- Removed the project sandbox image after verification so no Nevaarize containers, images, or volumes remain.

## Verification Evidence
- `./scripts/test.sh hygiene` passed `3/3` language hygiene checks with host budget `0.90` CPU and `2903 MB` RAM.
- A resource-capped Docker check with `--network=none --cpus=0.9 --memory=2900m` passed principle document existence, README and internals index links, change-control wording, relative link resolution, em dash rejection, and emoji rejection.
- Commits: `3048d30` principle document, `4f72d5c` README and internals links.
- Docker cleanup: `nevaarize-test:latest` removed; image footprint reduced from `6.607GB` to `2.775GB`; no Nevaarize containers, images, or volumes remain.

## Context / Notes
- Target files: `docs/internals/development-principles.md`, `README.md`, `docs/internals/README.md`
- Dependencies: None
