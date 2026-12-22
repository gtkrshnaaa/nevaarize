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
- [x] Remove the N logo and all brand chips/icons from the navbar
- [x] Replace active pill padding with a plain left indicator line and zero background
- [x] Enforce simple minimalist dark monochrome UI with zero border radius, shadows, blur, or gradients anywhere
- [x] Fix code block language marker so it stays pinned in a toolbar while code scrolls horizontally
- [x] Add a Copy button to every code block with clipboard API and fallback support
- [x] Fix bottom page navigation spacing and duplicate dividers on desktop and mobile
- [x] Keep mobile previous and next navigation side by side left and right instead of stacked
- [x] Replace Unicode arrow glyphs with ASCII < and > and remove non-keyboard tree glyphs from HTML docs

## Revision 2 Evidence
- Removed brand-mark SVG and docs badge from all 18 HTML pages; topbar brand is now plain Nevaarize text.
- Rebuilt navigation CSS as flat monochrome: 1px hairline borders, solid black surfaces, no backdrop blur, no shadows, no gradients, and no border-radius declarations anywhere in docs/assets/css/style.css.
- Active nav state now uses only a 2px white left border line with white text and transparent background; all links share identical padding so there is no pill or layout shift.
- Sidebar scrollbar hidden, filter input and kbd hint are square, mobile drawer is square and full-height below the 60px topbar.
- Headless Chrome desktop 1440x1000 and mobile 390x844 renders verified; CDP check confirmed brandMark=false, brandTag=false, brandText=Nevaarize, menu-toggle radius 0px, active background transparent with 2px left border, drawer open aria-expanded true.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 hygiene checks after revision.

## Revision 3 Evidence
- Wrapped all 86 code blocks across all 18 HTML pages in `.code-block` shells with a separate `.code-toolbar` containing the language label and Copy button; the language marker and button no longer scroll with horizontal code overflow.
- Added docs/assets/js/code-blocks.js with navigator.clipboard.writeText primary path, legacy execCommand textarea fallback, Copied feedback state, 1.6s reset, and per-button initialization guard.
- CDP mobile test verified toolbar bounding rect stayed identical before and after pre.scrollLeft moved to max (x=32.1875, right=357.8125, top=535.15625), with horizontal overflow scrollWidth 625 vs clientWidth 326.
- CDP copy test on secure localhost verified navigator.clipboard content matched the exact 96-character quick-install command, label changed to Copied, and is-copied state toggled true then reset to Copy.
- tests/docs/run_docs_tests.py now guards code-block shell, data-code-copy button, and code-blocks.js script markers on every HTML page.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 hygiene checks; node --check passed for code-blocks.js, highlight.js, and menu.js.

## Revision 4 Evidence
- Removed redundant <hr> before every .page-nav and collapsed bottom navigation into a clean two-column grid on desktop and stacked rows on mobile with a single divider between Previous and Next.
- Removed nested mobile card borders and spacing; footer now uses a single hairline top border with structured Nevaarize Documentation, MIT License, GitHub, and Wiki items and stacked mobile alignment.
- Reduced main bottom padding and footer margins to remove the large empty gap below content.
- Headless Chrome mobile 390x844 and desktop 1440x1000 bottom-of-page renders verified clean alignment; CDP metrics showed mobile nav rows 63px/62px, footer compact 73px, desktop nav 62px with two 348px columns, and zero stray content-level hr elements before page-nav.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 hygiene checks after revision.

## Revision 5 Evidence
- Mobile .page-nav now keeps the same two-column grid as desktop with minmax(0, 1fr) columns, 16px gap, top hairline, and no per-link bottom borders.
- Previous stays left aligned and Next stays right aligned at all widths; hidden placeholder preserves right-edge placement for the first page.
- Mobile labels use 0.58rem uppercase tracking and titles use 0.84rem/1.35 line height.
- CDP mobile 390x844 check confirmed 157px columns for installation, index, and troubleshooting; all links stay on one horizontal row with clean spacing.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 hygiene checks.

## Revision 6 Evidence
- Replaced every previous/next arrow glyph (17 left arrows and 18 right arrows) with HTML-escaped ASCII &lt; and &gt; across all 18 HTML pages.
- Replaced box-drawing tree characters in installation.html with plain ASCII |--, `-- and | so the docs site contains zero non-ASCII characters.
- Added an ASCII-only regression guard to tests/docs/run_docs_tests.py for every static HTML page.
- Verified zero non-ASCII characters remain in docs HTML, CSS, and JavaScript assets; ./scripts/test.sh docs passed 68/68 docs checks and 3/3 hygiene checks.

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
