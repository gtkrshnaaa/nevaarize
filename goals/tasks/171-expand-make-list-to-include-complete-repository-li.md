---
id: "171"
title: "Expand make list to include complete repository listing"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Expand make list to include complete repository listing

## Description
Expand `make list` so `z_listing/listing.txt` contains a complete listing of all tracked/project files across source, docs, examples, benchmarks, scripts, tests, tasks, todo, and root configuration files, instead of only `core`, `examples`, `languagebench`, and `Makefile`. The target must exclude generated artifacts and hidden tool directories, work inside the Docker sandbox where git may be unavailable, and report the listed file count.

## Acceptance Criteria
- [x] `make list` lists every tracked/project file across `core`, `docs`, `examples`, `languagebench`, `scripts`, `tasks`, `tests`, `todo`, and root configuration files
- [x] Output excludes generated artifacts and hidden tool directories (`build`, `bin`, `dist`, `z_listing`, `.git`, hidden context directories)
- [x] Target works with a git-less sandbox fallback and preserves the existing `core-list` target
- [x] `make help` describes the complete repository listing
- [x] Verification runs inside the Docker sandbox and confirms expected files, exclusions, and file count

## Verification Evidence
- `./scripts/test.sh shell`: `make list` generated `z_listing/listing.txt` with 1,800 files matching all tracked files plus the active task file; `make help` reports `Generate complete repository listing`; `make core-list` still generates `z_listing/core_listing.txt`.
- Checked representative files from every top-level directory and root configuration file.
- Checked exclusions: no `.git`, hidden context directories, `bin`, `build`, `dist`, `z_listing`, generated `.nmod`, generated Claw `.csv`/`.json` data, or temporary/corpus/output directories.
- Checked file-set parity against `git ls-files` (plus the active task file): exact set equality, including tracked `examples/stdlibtest/stdClaw/data/crawler_test.html`.

## Context / Notes
- Target files: `Makefile`
- Output: `z_listing/listing.txt` (ignored by git)
- Dependencies: None
