---
id: "210"
title: "Document absolute Nevaarize development principles"
type: "docs"
status: "in-progress"
created_at: "2026-12-24"
updated_at: "2026-12-24"
---

# [Docs] Document absolute Nevaarize development principles

## Description
Document the absolute Nevaarize development principles in the internals documentation and make them prominent from the repository entry points.

## Acceptance Criteria
- [ ] Create `docs/internals/development-principles.md` with the five non-negotiable principles: Linux x86-64 only, no syntax changes, highest speed and lowest resource use, zero external dependencies, and current C++ standards
- [ ] Encode change control that allows only `@gtkrshnaaa` to modify the principles document through a direct manual edit
- [ ] Link the principles prominently from the root `README.md`
- [ ] Add the principles document to the `docs/internals/README.md` table of contents
- [ ] Verify documentation hygiene and repository checks inside the resource-capped Docker sandbox

## Context / Notes
- Target files: `docs/internals/development-principles.md`, `README.md`, `docs/internals/README.md`
- Dependencies: None
