---
id: 291
title: Resolve bare local CLI command names to <cmd>.nva, engine/cli/<cmd>.nva, or cli/<cmd>.nva
type: feat
status: done
goal: null
created_at: 2026-12-28T12:13:00+00:00
---

# Task 291: Resolve Local CLI Commands

- [x] Add generic bare-command resolution in `core/src/main.cpp` (`<cmd>.nva`, `engine/cli/<cmd>.nva`, `cli/<cmd>.nva`) with zero framework-specific hardcoding.
- [x] Build release binary in ephemeral Docker container (`clang++ -std=c++26 -Oz -flto`).
- [x] Verify `nevaarize sovereign version` works inside `products/framework/supremacy/` and `nevaarize harnaassy version` works inside `products/framework/harnaassy/`.
- [x] Clean up ephemeral Docker image and build cache, commit, and push to `devv` and `main`.
