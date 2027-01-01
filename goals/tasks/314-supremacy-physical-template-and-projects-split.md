---
id: 314
title: Physically separate template/supremacy/ and standalone projects/kestrel-systems/
type: refactor
status: done
goal: null
created_at: 2026-12-29T01:21:59Z
---

# Task 314: Physical Template & Standalone Project Separation

- [x] Move `products/framework/supremacy/template/*` into `products/framework/supremacy/template/supremacy/`.
- [x] Copy Kestrel Systems into a fully standalone `products/framework/supremacy/projects/kestrel-systems/` app with its own `run.sh`.
- [x] Update `products/framework/supremacy/install.sh` and `products/framework/supremacy/README.md` to reference `template/supremacy/`.
- [x] Verify grammar (`0 errors`), `runSupremacyTests.nva`, standalone True AOT `install.sh` build, and restart live preview from `projects/kestrel-systems/run.sh 19999`.
- [x] Commit and push to `devv` and `main`.
