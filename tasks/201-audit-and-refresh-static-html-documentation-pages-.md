---
id: "201"
title: "Audit and refresh static HTML documentation pages and remove legacy custom domain references"
type: "docs"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Docs] Audit and refresh static HTML documentation pages and remove legacy custom domain references

## Description
Audit and refresh static HTML documentation pages and remove legacy custom domain references

## Acceptance Criteria
- [x] Audit all static HTML documentation pages for stale, missing, or incorrect information
- [x] Remove every legacy nevaarize.gtkrshnaaa.my.id reference and use the GitHub Pages URL https://gtkrshnaaa.github.io/nevaarize/
- [x] Standardize canonical, Open Graph, Twitter, keywords, and JSON-LD metadata on all HTML pages
- [x] Fix async function typos in HTML pages, language reference, and embedded module documentation
- [x] Correct stale syntax highlighter keywords and built-in names
- [x] Expand installation, data structures, standard library, SIMD, and module pages with accurate details
- [x] Add complete CLI Reference, Security & Sandbox, Testing & Verification, and Troubleshooting & FAQ pages
- [x] Update navigation, page chain, sitemap.xml, robots.txt, and documentation regression guard
- [x] Verify docs, hygiene, HTML links, metadata, JSON-LD, and JavaScript syntax

## Verification Evidence
- 18 static HTML pages verified: 14 refreshed pages plus new pages/pages cli.html, security.html, testing.html, and troubleshooting.html.
- Every HTML page has a unique title and description, canonical link, matching og:url, Open Graph and Twitter tags, JSON-LD block, and GitHub Wiki link in navigation.
- All legacy nevaarize.gtkrshnaaa.my.id links removed; tracked docs use https://gtkrshnaaa.github.io/nevaarize/ only. GitHub Pages API reports cname: null, so no custom domain configuration remains.
- Added docs/robots.txt pointing to docs/sitemap.xml and regenerated sitemap.xml with all 18 GitHub Pages URLs and 2026-12-22 lastmod.
- Fixed async functiontion typos in HTML snippets and functiontions wording in docs/mddocs/LANGUAGEREFERENCE.md and core/src/docs_modules.cpp; rebuilt release binary.
- Corrected docs/assets/js/highlight.js keywords (try, catch, throw, finally, true, false, and, or, stdlib, import, struct) and built-ins (print, write, len, type, int, float, str, Range), removing stale internal helper names and non-keywords nil/not.
- Refreshed index async example for true concurrent tasks, updated strict-default performance table to match README, expanded installation guide with options/PATH/update/uninstall/release/troubleshooting, added array methods and map semantics, expanded standard library module descriptions and capability policy, and linked module pages to canonical wiki references.
- HTML validation script checked all 18 pages: zero broken relative links, zero metadata/canonical mismatches, valid JSON-LD, no em dashes, no emojis, no legacy domain or stale attribution.
- node --check passed for docs/assets/js/highlight.js and docs/assets/js/menu.js.
- Headless Chrome rendered index, cli, security, testing, and troubleshooting pages at 1280x1400 with new sidebar/navigation layout intact.
- ./scripts/test.sh docs passed 68/68 docs checks and 3/3 language hygiene checks after release rebuild.
- tests/docs/run_docs_tests.py now guards canonical URL, og:url, sitemap coverage, legacy domain, and functiontion regression markers without changing the 68-check count.

## Context / Notes
- Target files: docs/index.html, docs/pages/*.html, docs/assets/js/highlight.js, docs/sitemap.xml, docs/robots.txt, docs/mddocs/LANGUAGEREFERENCE.md, core/src/docs_modules.cpp, tests/docs/run_docs_tests.py
- Dependencies: None
