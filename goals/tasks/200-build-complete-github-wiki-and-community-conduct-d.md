---
id: "200"
title: "Build complete GitHub Wiki and community conduct documentation"
type: "docs"
status: "done"
created_at: "2026-12-22"
updated_at: "2026-12-22"
---

# [Docs] Build complete GitHub Wiki and community conduct documentation

## Description
Build complete GitHub Wiki and community conduct documentation

## Acceptance Criteria
- [x] Publish a complete, organized GitHub Wiki covering start, language, all 18 standard library modules, internals, security, testing, benchmarks, examples, and community
- [x] Add wiki sidebar and footer navigation with valid internal links across all wiki pages
- [x] Add repository Code of Conduct with a professional, gentle solo-maintainer contribution policy
- [x] Add repository Contributing Guide aligned with the Code of Conduct and wiki
- [x] Link the GitHub Wiki and community files from README documentation map and contributing section
- [x] Align JIT architecture documentation type tags and GC promotion wording with the current engine
- [x] Verify docs, language hygiene, packaging, and live wiki pages

## Verification Evidence
- GitHub Wiki initialized and published at https://github.com/gtkrshnaaa/nevaarize/wiki with 52 Markdown pages including Home, sidebar, footer, 18 standard library module references, language specifications, internals, security, testing, benchmarks, examples, glossary, troubleshooting, and community pages.
- Wiki repository commits pushed to master; live page checks returned HTTP 200 for Home, Getting Started, Standard Library, Standard Library json, Code of Conduct, and Security Model.
- Internal wiki link scan found zero broken page links; external repository blob links were checked against existing repository paths.
- CODE_OF_CONDUCT.md and CONTRIBUTING.md added at repository root, with a respectful policy explaining that the public repository is currently maintained solo and external pull requests may not be reviewed or answered promptly.
- README documentation map and contributing section link to the GitHub Wiki, Code of Conduct, and Contributing Guide.
- docs/internals/jit-architecture.md updated to list NATIVE tag 9 and ASYNC_HANDLE tag 10 and to describe two-cycle GC aging and promotion.
- `./scripts/test.sh docs` passed 68/68 checks; `./scripts/test.sh hygiene` passed 3/3 checks; `./scripts/test.sh packaging` passed 9/9 checks.
- GitHub repository description and topics updated for professional discoverability.

## Context / Notes
- Target files: README.md, CODE_OF_CONDUCT.md, CONTRIBUTING.md, docs/internals/jit-architecture.md, GitHub Wiki repository
- Dependencies: None
