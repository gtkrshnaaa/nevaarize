---
id: 297
title: Add live localhost HTTP server with real .bone.nva view rendering and informative error pages
type: feat
status: done
goal: null
created_at: 2026-12-28T13:24:33+00:00
---

# Task 297: Supremacy Live Localhost Server & Informative Errors

- [x] Upgrade `engine/errors.nva` with `formatErrorDetailed` and `notFoundDetailed` (informative XSS-safe HTML error page + structured JSON error payload).
- [x] Add `engine/view.nva` to load `.bone.nva` layouts and pages from disk with explicit missing-file errors (`ViewResult`).
- [x] Add `public/serve.nva` running a real `stdlib http` server on `127.0.0.1` serving `/`, `/api/health`, `/error-demo`, and `/*` (404).
- [x] Verify `-grammar` (`0 errors, 0 warnings`), boot server live on `127.0.0.1:8088`, `curl -i` every route (`GET /` 200 HTML with `.bone.nva` layout/`@if`/`@for`/`&amp;` escaping, `GET /api/health` 200 JSON, `GET /error-demo` 500 error card, `GET /does-not-exist` 404 error card), confirm missing template produces clean 500 card naming exact path, shut down cleanly, and confirm `runSupremacyTests.nva` stays `24/24`.
- [x] Commit and push to `devv` and `main`.
