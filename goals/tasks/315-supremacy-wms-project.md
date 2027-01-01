---
id: 315
title: Build standalone Warehouse Management System (WMS) project under products/framework/supremacy/projects/wms/
type: feat
status: done
goal: null
created_at: 2026-12-29T01:27:17Z
---

# Task 315: Standalone Supremacy WMS Project

- [x] Scaffold `products/framework/supremacy/projects/wms/` with its own `engine/`, `.gitignore`, `storage/`, and realistic seed data (`items.json`, `warehouses.json`, `movements.json`).
- [x] Implement `app/models/wmsStore.nva`, `app/controllers/wmsController.nva`, `routes/{web,api}.nva`, and `public/serve.nva`.
- [x] Build crisp monochrome light enterprise UI (`views/layouts/wms.bone.nva`, `views/wms/{overview,items,warehouses,movements}.bone.nva`, `public/assets/wms.css`) with fixed sidebar, mobile hamburger, and status pills.
- [x] Verify grammar (`0 errors`), launch on port `20000`, run live E2E `curl` matrix (SKU CRUD, stock IN/OUT movement + negative-stock guard, warehouse CRUD, JSON API) + Playwright desktop/mobile screenshot audit.
- [x] Update `projects/README.md`, commit, and push to `devv` and `main`.
