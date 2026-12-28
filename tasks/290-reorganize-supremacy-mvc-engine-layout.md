---
id: 290
title: Reorganize supremacy framework into MVC root surface and deep engine/ directory
type: refactor
status: done
goal: null
created_at: 2026-12-28T12:03:06+00:00
---

# Task 290: Reorganize Supremacy MVC + Engine Layout

- [x] Replace flat `src/`/`cli/`/`templates/` with MVC root (`public/`, `routes/`, `app/`, `views/`, `database/`, `config/`, `storage/`) and deep `engine/` core.
- [x] Put working starter `.nva` modules in `config/app.nva`, `public/main.nva`, `engine/bone.nva`, `engine/cli/sovereign.nva`, and `tests/runSupremacyTests.nva` (plus clean `.gitkeep` placeholders for empty dirs).
- [x] Update `products/framework/supremacy/README.md`.
- [x] Verify all 8 `.nva` files pass `./bin/nevaarize -grammar` and execute cleanly with `./bin/nevaarize` (note: `-grammar` scans `*.bone.nva` because of the `.nva` suffix).
- [x] Commit and push to `devv` and `main`.
