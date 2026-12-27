#!/usr/bin/env python3
"""G005 typed mode torture and adversarial boundary tests."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"

TORTURE_CASES: list[tuple[str, str]] = [
    (
        "typed_recursion",
        """
function fib(n: int): int {
    if (n <= 1) {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}
res: int = fib(18)
print(res)
""",
    ),
    (
        "deep_generic_nesting",
        """
cube: array<array<array<int>>> = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]]
total: int = 0
for (plane in cube) {
    for (row in plane) {
        for (val in row) {
            total = total + val
        }
    }
}
print(total)
""",
    ),
    (
        "typed_struct_mutation",
        """
struct Counter {
    value: int,
    step: int
}
c: Counter = Counter(0, 3)
i: int = 0
while (i < 50) {
    c.value = c.value + c.step
    i = i + 1
}
print(c.value)
""",
    ),
    (
        "typed_boundary_try_catch",
        """
function dynamicVal(flag: bool): any {
    if (flag) {
        return 42
    }
    return "bad"
}
caught: int = 0
a: int = dynamicVal(true)
try {
    b: int = dynamicVal(false)
    print(b)
} catch (err) {
    caught = 1
}
print(a, caught)
""",
    ),
    (
        "typed_async_loop",
        """
async function computeSquare(x: int): int {
    return x * x
}
sum: int = 0
i: int = 1
while (i <= 10) {
    t: task<int> = computeSquare(i)
    sq: int = await t
    sum = sum + sq
    i = i + 1
}
print(sum)
""",
    ),
    (
        "typed_map_operations",
        """
scores: map<string, int> = {"alpha": 10, "beta": 20, "gamma": 30}
scores["delta"] = 40
print(scores["alpha"] + scores["beta"] + scores["gamma"] + scores["delta"])
""",
    ),
]


def main() -> int:
    if not BIN.exists():
        print(f"[FAIL] binary missing: {BIN}", file=sys.stderr)
        return 1

    passed = 0
    total = len(TORTURE_CASES)
    with tempfile.TemporaryDirectory(prefix="nva_typed_torture_") as td:
        for name, code in TORTURE_CASES:
            path = Path(td) / f"{name}.nva"
            path.write_text(code.lstrip(), encoding="utf-8")
            g = subprocess.run([str(BIN), "-grammar", str(path)], capture_output=True, text=True, timeout=30)
            v = subprocess.run([str(BIN), "--verify-jit", str(path)], capture_output=True, text=True, timeout=30)
            if g.returncode == 0 and v.returncode == 0:
                print(f"[PASS] {name}")
                passed += 1
            else:
                print(f"[FAIL] {name}: g={g.returncode} {g.stdout}{g.stderr} v={v.returncode} {v.stdout}{v.stderr}", file=sys.stderr)

    print(f"\n[SUMMARY] typed torture suite: {passed}/{total}")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
