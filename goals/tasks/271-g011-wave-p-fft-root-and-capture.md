---
id: 271
title: G011 Wave P - Freestanding math.Root and math.Fft/Ifft (x87 fsincos DFT/IDFT)
type: feature
status: done
goal: G011
created_at: 2026-12-28T03:28:00+00:00
---

# Task 271: G011 Wave P (DFT/IDFT + Root)

- [x] Add freestanding `mathDft(re, im, inverse)` (x87 `fsincos`, returns `MapObj* {"re": arr, "im": arr}`) and `mathRoot(xs, ys)` stubs to `core/include/aot_elf.hpp` and `core/src/aot_elf.cpp`.
- [x] Wire `math.Fft`, `math.Ifft`, and `math.Root` in `core/src/aot_compiler.cpp` with `exprElemKind` propagation for `back["re"][0]`.
- [x] Add Wave P test `math_root_and_fft_ifft` to `tests/aot/runAotTests.nva` (`31/31` PASS).
- [x] Verify in Docker (`make release` 0 warnings, `AOT 31/31`, `regressions 6/6`, full `examples/` audit: **`1,612/1,628` = `99.0%`**, `16` fail-closed, `0` ICEs), commit & push `devv` + `main`.
