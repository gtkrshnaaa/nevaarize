---
id: "202"
title: "Redesign static HTML documentation navbar and mobile navigation UI"
type: "design"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Design] Redesign static HTML documentation navbar and mobile navigation UI

## Description
Redesign static HTML documentation navbar and mobile navigation UI

## Acceptance Criteria
- [x] Replace the plain sidebar-only navigation with a polished top navigation bar and redesigned sidebar
- [x] Add brand mark, breadcrumb context, version chip, and external Wiki/GitHub actions to the topbar
- [x] Add styled navigation filter input with keyboard shortcut and empty-state feedback
- [x] Add accessible mobile drawer with backdrop, animated menu icon, Escape close, and aria-expanded state
- [x] Improve active, hover, focus-visible, and pressed states across all navigation controls
- [x] Keep all 18 HTML pages on the shared navigation shell with valid links and canonical metadata
- [x] Verify docs tests, hygiene, JavaScript syntax, desktop/mobile rendering, drawer behavior, and filter behavior

## Verification Evidence
- All 18 HTML pages now share a fixed translucent topbar with N mark, Nevaarize wordmark, docs badge, page breadcrumb, v0.2.3 chip, and Wiki/GitHub links, plus a refined sidebar with search filter, grouped links, active indicator, sidebar metadata, and skip-to-content link.
- Mobile breakpoint under 1024px uses a slide-in drawer with backdrop blur, animated hamburger-to-close icon, focus-visible outlines, body scroll lock, Escape close, and automatic close on navigation or desktop resize.
- Navigation filter filters groups and links live, shows "No matching pages" when empty, supports "/" focus shortcut, and clears with Escape.
- Headless Chrome desktop 1440x1000 render verified the new topbar/sidebar layout; mobile 390x844 render verified the topbar and slide-in open drawer.
- CDP interaction test verified drawer aria-expanded false/true/false, overlay activation, body overflow lock, filter result for "security" showing Reference > Security & Sandbox, empty-state behavior, and close behavior.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 language hygiene checks; node --check passed for docs/assets/js/menu.js and docs/assets/js/highlight.js; custom HTML link/marker validation passed for all 18 pages.
- tests/docs/run_docs_tests.py now guards topbar, docsSidebar, navFilter, and skip-link markers in every HTML page without changing the 68-check count.

## Context / Notes
- Target files: docs/assets/css/style.css, docs/assets/js/menu.js, docs/index.html, docs/pages/*.html, tests/docs/run_docs_tests.py
- Dependencies: None
