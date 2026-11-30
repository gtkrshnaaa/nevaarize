---
id: "012"
title: "Pass 100/100 hardening gate with 10k differential runs, grammar-aware JIT fuzzing, and strict output checks"
type: "test"
status: "todo"
created_at: "2026-11-30"
updated_at: "2026-11-30"
---

# [Test] Pass 100/100 hardening gate with 10k differential runs, grammar-aware JIT fuzzing, and strict output checks

## Description
Close every remaining verification gate in Section 4 and Section 6 of `docs/internals/testing-and-hardening-plan.md`:
1. Upgrade `tests/fuzz/fuzz_jit.cpp` to grammar-aware structured program synthesis/mutation covering expressions, loops (`while`, `for Range`, `break`, `continue`), recursion, structs, arrays, maps, and `try`/`catch`/`finally`.
2. Upgrade `scripts/test.sh verify` to run >= 10,000 differential programs (`diff_runner.py --check-no-opt --count 10000 --seed 2026`), UBSan checks alongside ASan/LSan, and Valgrind leak checks (`Dockerfile` updated with `valgrind` + fallback check).
3. Upgrade `examples/runExamples.sh` / `tests/runner.py` so example verification asserts non-empty expected outputs / golden invariants (catching silent no-ops like empty `stdString.nva` output), plus verify `examples/benchmarks/benchmark.nva` performance guard.
4. Run full `scripts/test.sh verify` in Docker sandbox, update `examples/verification_report.txt`, and sync `devv` and `main`.

## Acceptance Criteria
- [ ] `tests/fuzz/fuzz_jit.cpp` performs grammar-aware structured mutation across full language constructs with 0 crashes/leaks
- [ ] `scripts/test.sh verify` executes >= 10,000 differential programs (`failures=0`), UBSan + ASan + LSan + STRESS_GC + Valgrind checks cleanly
- [ ] `examples/runExamples.sh` enforces output assertions (0 silent empty-output false passes) and `266/266` examples pass
- [ ] `examples/benchmarks/benchmark.nva` passes with zero performance regression
- [ ] `examples/verification_report.txt` updated and branches `devv` and `main` synced

## Context / Notes
- Target files: `Dockerfile`, `Makefile`, `scripts/test.sh`, `examples/runExamples.sh`, `examples/stdlibtest/stdString/stdString.nva`, `tests/fuzz/fuzz_jit.cpp`, `tests/runner.py`, `examples/verification_report.txt`
- Dependencies: `008`, `009`, `010`, `011`
