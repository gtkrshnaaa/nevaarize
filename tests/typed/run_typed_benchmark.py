#!/usr/bin/env python3
"""G005 typed vs dynamic benchmark overlay with checksum parity."""

import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"

WORKLOADS: list[tuple[str, str, str]] = [
    (
        "int_sum",
        """
function run(n) {
    acc = 0
    i = 0
    while (i < n) {
        acc = acc + i
        i = i + 1
    }
    return acc
}
print(run(2000000))
""",
        """
function run(n: int): int {
    acc = 0
    i = 0
    while (i < n) {
        acc = acc + i
        i = i + 1
    }
    return acc
}
print(run(2000000))
""",
    ),
    (
        "float_arith",
        """
function run(n) {
    acc = 0.0
    i = 0
    while (i < n) {
        acc = acc + float(i) * 0.125
        i = i + 1
    }
    return acc
}
print(run(500000))
""",
        """
function run(n: int): float {
    acc = 0.0
    i = 0
    while (i < n) {
        acc = acc + float(i) * 0.125
        i = i + 1
    }
    return acc
}
print(run(500000))
""",
    ),
    (
        "struct_dot",
        """
struct Vec { x, y }
function dot(a, b) {
    return a.x * b.x + a.y * b.y
}
a = Vec(1.5, 2.5)
b = Vec(3.0, 4.0)
acc = 0.0
i = 0
while (i < 200000) {
    acc = acc + dot(a, b)
    i = i + 1
}
print(acc)
""",
        """
struct Vec { x: float, y: float }
function dot(a: Vec, b: Vec): float {
    return a.x * b.x + a.y * b.y
}
a: Vec = Vec(1.5, 2.5)
b: Vec = Vec(3.0, 4.0)
acc = 0.0
i = 0
while (i < 200000) {
    acc = acc + dot(a, b)
    i = i + 1
}
print(acc)
""",
    ),
]


def measure(path: Path, runs: int = 5) -> tuple[str, float]:
    best = float("inf")
    output = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        proc = subprocess.run([str(BIN), str(path)], capture_output=True, text=True, timeout=30)
        dt = (time.perf_counter() - t0) * 1000.0
        if proc.returncode != 0:
            raise RuntimeError(f"failed {path}: {proc.stdout}\n{proc.stderr}")
        output = proc.stdout.strip()
        if dt < best:
            best = dt
    return output, best


def main() -> int:
    if not BIN.exists():
        print(f"[FAIL] binary missing: {BIN}", file=sys.stderr)
        return 1

    passed = 0
    with tempfile.TemporaryDirectory(prefix="nva_typed_bench_") as td:
        for name, dyn_code, typ_code in WORKLOADS:
            dyn_path = Path(td) / f"{name}_dyn.nva"
            typ_path = Path(td) / f"{name}_typ.nva"
            dyn_path.write_text(dyn_code.lstrip(), encoding="utf-8")
            typ_path.write_text(typ_code.lstrip(), encoding="utf-8")
            dyn_out, dyn_ms = measure(dyn_path)
            typ_out, typ_ms = measure(typ_path)
            if dyn_out != typ_out:
                print(f"[FAIL] {name}: checksum mismatch dyn={dyn_out!r} vs typ={typ_out!r}", file=sys.stderr)
                continue
            print(f"[PASS] {name}: checksum={typ_out} dynamic={dyn_ms:.2f}ms typed={typ_ms:.2f}ms ratio={dyn_ms/typ_ms:.2f}x")
            passed += 1

    print(f"\n[SUMMARY] typed benchmark overlay: {passed}/{len(WORKLOADS)}")
    return 0 if passed == len(WORKLOADS) else 1


if __name__ == "__main__":
    raise SystemExit(main())
