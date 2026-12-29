---
id: 313
title: Reorganize products/framework/supremacy into template/ and projects/ folders
type: refactor
status: done
goal: null
created_at: 2026-12-29T01:18:16Z
---

# Task 313: Separate Supremacy template/ and projects/

- [x] Move framework template directories (`app`, `config`, `database`, `engine`, `public`, `routes`, `skeleton`, `storage`, `tests`, `views`, `.gitignore`) into `products/framework/supremacy/template/`.
- [x] Create `products/framework/supremacy/projects/README.md` and `products/framework/supremacy/projects/kestrel-systems/{README.md,run.sh}`.
- [x] Update `products/framework/supremacy/install.sh` and `products/framework/supremacy/README.md` for the `template/` + `projects/` structure.
- [x] Verify grammar (`0 errors`), `runSupremacyTests.nva`, standalone True AOT `install.sh` build, and restart live preview on port `19999`.
- [x] Commit and push to `devv` and `main`.
