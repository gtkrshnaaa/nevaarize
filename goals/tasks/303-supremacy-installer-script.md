---
id: 303
title: Add standalone Supremacy CLI installer script targeting $HOME/.local/bin/supremacy
type: feat
status: done
goal: null
created_at: 2026-12-28T16:58:04+00:00
---

# Task 303: Supremacy Standalone CLI Installer

- [x] Add `products/framework/supremacy/install.sh` (supports `--install-dir`, `--source-dir`, `--ref`, `--repo`, `--nevaarize-bin`, and `curl -fsSL ... | bash`).
- [x] Compile `engine/cli/sovereign.nva` via `nevaarize build` into `<install-dir>/supremacy` (`0755`, `48,038` bytes, zero engine) and verify `supremacy sovereign version` and `supremacy sovereign routes` work via `PATH` without `./`.
- [x] Document quick install in `products/framework/supremacy/README.md`.
- [x] Commit and push to `devv` and `main`.
