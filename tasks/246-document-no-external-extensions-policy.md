---
id: "246"
title: "Document no-external-extensions policy and pure .nva driver model"
type: "docs"
status: "done"
created_at: "2026-12-27"
updated_at: "2026-12-27"
---

# [Docs] Document no-external-extensions policy and pure .nva driver model

## Description
Add concise internal policy documentation stating Nevaarize's zero-`dlopen` / no-external-C-extension stance and pure `.nva` library/driver model powered by `import stdlib baremetal as bm` and G005/G006 static types.

## Acceptance Criteria
- [x] Create `docs/internals/no-external-extensions.md`
- [x] Link it from `docs/internals/README.md`
- [x] Add concise summary in embedded `nevaarize docs` (`core/src/docs_platform.cpp`)
- [x] Leave `docs/internals/development-principles.md` untouched
- [x] Commit atomically on `devv` and verify docs/hygiene checks pass
