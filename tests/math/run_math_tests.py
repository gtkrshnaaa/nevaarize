#!/usr/bin/env python3
"""G009 high-performance math arsenal accuracy, edge-case, and parity suite."""

from __future__ import annotations

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"


def run_modes(script_path: Path) -> tuple[str, str, str]:
    outs = []
    for flags in ([], ["--jit-no-opt"], ["--eval-oracle"]):
        proc = subprocess.run(
            [str(BIN), *flags, str(script_path)],
            cwd=ROOT,
            capture_output=True,
            text=True,
            timeout=30,
        )
        if proc.returncode != 0:
            raise AssertionError(
                f"mode {flags} failed rc={proc.returncode}\nstdout={proc.stdout}\nstderr={proc.stderr}"
            )
        outs.append(proc.stdout.strip())
    return outs[0], outs[1], outs[2]


TESTS: dict[str, tuple[str, str]] = {
    "constants_core_ieee": (
        """
import stdlib math as m

function main(): void {
    print(m.IsNaN(m.NaN))
    print(m.IsInf(m.Inf))
    print(m.IsFinite(m.Pi))
    print(m.IsFinite(m.Inf))
    print(m.Round(m.Tau / m.Pi))
    print(m.Log2(1024.0))
    print(m.Exp2(10.0))
    print(m.Cbrt(27.0))
    print(m.Hypot(3.0, 4.0))
    print(m.Fma(2.0, 3.0, 4.0))
    print(m.Trunc(-3.9))
    print(m.Sign(-42.0))
    print(m.Clamp(15.0, 0.0, 10.0))
    print(m.Lerp(10.0, 20.0, 0.25))
    print(m.CopySign(5.0, -1.0))
    print(m.IsNaN(m.Sqrt(-1.0)))
    print(m.Sqrt(25))
    print(m.Abs(-7))
    print(m.Floor(-2.1))
    print(m.Ceil(2.1))
    print(m.Trunc(2.9))
    print(m.Abs(0.0))
}

main()
""",
        "1\n1\n1\n0\n2.0\n10.0\n1024.0\n3\n5.0\n10.0\n-3.0\n-1.0\n10.0\n12.5\n-5.0\n1\n5.0\n7.0\n-3.0\n3.0\n2.0\n0.0",
    ),
    "hyperbolic_and_special": (
        """
import stdlib math as m

function main(): void {
    print(m.Round(m.Sinh(0.0)))
    print(m.Round(m.Cosh(0.0)))
    print(m.Round(m.Tanh(0.0)))
    print(m.Round(m.Asinh(0.0)))
    print(m.Round(m.Acosh(1.0)))
    print(m.Round(m.Atanh(0.0)))
    print(m.Round(m.Erf(0.0)))
    print(m.Round(m.Erfc(0.0)))
    print(m.Round(m.Gamma(5.0)))
    print(m.Round(m.Beta(2.0, 3.0) * 12.0))
}

main()
""",
        "0.0\n1.0\n0.0\n0.0\n0.0\n0.0\n0.0\n1.0\n24.0\n1.0",
    ),
    "number_theory_and_bitops": (
        """
import stdlib math as m

function main(): void {
    print(m.Gcd(48, 18))
    print(m.Lcm(12, 18))
    print(m.ModPow(2, 10, 1000))
    print(m.ModInv(3, 11))
    print(m.IsPrime(97))
    print(m.IsPrime(100))
    print(m.NextPrime(100))
    print(m.Factorial(6))
    print(m.Perm(5, 3))
    print(m.Comb(10, 3))
    print(m.Popcnt(255))
    print(m.Clz(0))
    print(m.Ctz(8))
}

main()
""",
        "6\n36\n24\n4\n1\n0\n101\n720\n60\n120\n8\n64\n3",
    ),
    "stats_and_linalg": (
        """
import stdlib math as m

function main(): void {
    xs = [1.0, 2.0, 3.0, 4.0, 5.0]
    print(m.Sum(xs))
    print(m.Mean(xs))
    print(m.Variance(xs))
    print(m.Median(xs))
    print(m.Quantile(xs, 0.5))
    print(m.Round(m.Correlation(xs, xs)))
    print(m.Dot([1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0], [1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0]))
    print(m.Norm([3.0, 4.0]))
    cr = m.Cross([1.0, 0.0, 0.0], [0.0, 1.0, 0.0])
    print(cr[2])
    a = [[2.0, 1.0], [1.0, 3.0]]
    print(m.Round(m.Det(a)))
    sol = m.Solve(a, [5.0, 5.0])
    print(m.Round(sol[0]))
    print(m.Round(sol[1]))
}

main()
""",
        "15.0\n3.0\n2.0\n3.0\n3.0\n1.0\n36.0\n5.0\n1.0\n5.0\n2.0\n1.0",
    ),
    "numerical_and_fft": (
        """
import stdlib math as m

function main(): void {
    ys = [0.0, 1.0, 4.0, 9.0, 16.0]
    print(m.Round(m.Integrate(ys, 0.0, 4.0) * 3.0))
    print(m.Round(m.Diff(9.0, 1.0, 1.0)))
    print(m.Round(m.Root([0.0, 1.0, 2.0, 3.0], [-4.0, -3.0, 0.0, 5.0])))
    re = [1.0, 2.0, 3.0, 4.0]
    im = [0.0, 0.0, 0.0, 0.0]
    freq = m.Fft(re, im)
    back = m.Ifft(freq["re"], freq["im"])
    bre = back["re"]
    print(m.Round(bre[0]))
    print(m.Round(bre[1]))
    print(m.Round(bre[2]))
    print(m.Round(bre[3]))
}

main()
""",
        "64.0\n4.0\n2.0\n1.0\n2.0\n3.0\n4.0",
    ),
}


def main() -> int:
    if not BIN.exists():
        print(f"[FAIL] missing binary: {BIN}", file=sys.stderr)
        return 1
    passed = 0
    with tempfile.TemporaryDirectory(prefix="nva-math-g009-") as tmp:
        for name, (src, expected) in TESTS.items():
            script = Path(tmp) / f"{name}.nva"
            script.write_text(src, encoding="utf-8")
            j, noopt, ev = run_modes(script)
            if j != noopt or j != ev:
                raise AssertionError(f"{name}: parity mismatch\njit={j!r}\nnoopt={noopt!r}\neval={ev!r}")
            if j != expected:
                raise AssertionError(f"{name}: expected {expected!r}, got {j!r}")
            print(f"[PASS] {name} (jit == no-opt == eval-oracle)")
            passed += 1
    print(f"\n[SUMMARY] G009 math suite: {passed}/{len(TESTS)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
