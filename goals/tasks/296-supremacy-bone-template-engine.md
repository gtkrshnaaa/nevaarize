---
id: 296
title: Implement full pure-.nva .bone.nva template engine (comments, escaping, raw, @if/@else, @for, @section/@yield, @include, compileToNvaFunction)
type: feat
status: done
goal: null
created_at: 2026-12-28T13:19:06+00:00
---

# Task 296: Supremacy `.bone.nva` Template Engine

- [x] Expand `products/framework/supremacy/engine/bone.nva` with `stripComments`, `escapeHtml`, `renderVar`, `renderRaw`, `renderIf` (with `@else`), `renderFor`, `extractSection`, `renderLayout` (`@yield`), `renderInclude`, and `compileToNvaFunction`.
- [x] Add `views/layouts/base.bone.nva` and upgrade `views/welcome.bone.nva` to use `@section`/`@if`/`@else`/`@for`/`{{ }}`.
- [x] Expand `tests/runSupremacyTests.nva` to 24 real assertions covering every directive end-to-end.
- [x] Verify grammar (`0 errors, 0 warnings`), JIT (`24/24`), `--verify-jit` (`exit=0, bytes=589`), and True AOT (`39,542` B zero-engine ELF64, `JIT == AOT`).
- [x] Commit and push to `devv` and `main`.
