#!/usr/bin/env python3
"""G006 expanded static type system test suite (positive, negative, runtime)."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"

POSITIVE_CASES: list[tuple[str, str, str]] = [
    (
        "void_and_nil_narrowing",
        """
function greet(name: string): void {
    print(name)
}
function lookup(id: int): string? {
    if (id == 1) {
        return "ok"
    }
    return nil
}
res: string? = lookup(1)
if (res != nil) {
    s: string = res
    greet(s)
}
""",
        "ok",
    ),
    (
        "result_ok_and_err",
        """
function divide(a: int, b: int): result<int, string> {
    if (b == 0) {
        return err("zero")
    }
    return ok(a / b)
}
r1: result<int, string> = divide(20, 4)
r2: result<int, string> = divide(20, 0)
print(r1.isOk(), r1.value(), r2.isOk(), r2.error())
""",
        "1 5 0 zero",
    ),
    (
        "sized_primitives",
        """
a: i32 = 120
b: u32 = 400
c: u64 = 9000
d: f32 = 2.5
e: byte = 250
print(a, b, c, d, e)
""",
        "120 400 9000 2.5 250",
    ),
    (
        "tuple_return_and_destructure",
        """
function pair(a: int, b: int): (int, int) {
    return [a + b, a - b]
}
sumVal, diffVal = pair(10, 3)
print(sumVal, diffVal)
""",
        "13 7",
    ),
    (
        "tagged_enum_variants",
        """
enum JobState {
    queued,
    running(workerId: int),
    done(exitCode: int)
}
s0: JobState = JobState.queued
s1: JobState = JobState.running(7)
s2: JobState = JobState.done(0)
print(s0[1], s1[1], s1[2], s2[1], s2[2])
""",
        "queued running 7 done 0",
    ),
]

NEGATIVE_CASES: list[tuple[str, str, str]] = [
    (
        "void_return_value",
        "function f(): void {\n    return 1\n}\n",
        "Void function cannot return a value",
    ),
    (
        "void_nullable_rejected",
        "function f(): void? {\n}\n",
        "Type 'void' cannot be nullable",
    ),
    (
        "nil_to_non_nullable",
        "x: int = nil\n",
        "Type mismatch in binding 'x'",
    ),
    (
        "nullable_without_narrow",
        "x: string? = nil\ny: string = x\n",
        "Type mismatch in binding 'y'",
    ),
    (
        "byte_range_overflow",
        "b: byte = 300\n",
        "out of range for 'byte'",
    ),
    (
        "u32_negative_literal",
        "u: u32 = -5\n",
        "out of range for 'u32'",
    ),
    (
        "u64_negative_literal",
        "u: u64 = -1\n",
        "out of range for 'u64'",
    ),
    (
        "i32_overflow_literal",
        "v: i32 = 3000000000\n",
        "out of range for 'i32'",
    ),
    (
        "tuple_arity_mismatch",
        "function pair(): (int, int) {\n    return [1, 2]\n}\na, b, c = pair()\n",
        "Tuple destructuring arity mismatch",
    ),
    (
        "tuple_return_arity_mismatch",
        "function pair(): (int, int) {\n    return [1, 2, 3]\n}\n",
        "Tuple literal arity mismatch",
    ),
    (
        "enum_unknown_variant",
        "enum State {\n    idle\n}\ns: State = State.missing\n",
        "Enum 'State' has no variant 'missing'",
    ),
    (
        "enum_variant_arity_mismatch",
        "enum State {\n    running(workerId: int)\n}\ns: State = State.running(1, 2)\n",
        "expects 1 argument(s), got 2",
    ),
    (
        "enum_variant_type_mismatch",
        "enum State {\n    running(workerId: int)\n}\ns: State = State.running(\"bad\")\n",
        "expects 'int', got 'string'",
    ),
]


def main() -> int:
    if not BIN.exists():
        print(f"[FAIL] binary missing: {BIN}", file=sys.stderr)
        return 1

    passed = 0
    total = 0
    with tempfile.TemporaryDirectory(prefix="nva_g006_") as td:
        for name, code, expected_out in POSITIVE_CASES:
            p = Path(td) / f"{name}.nva"
            p.write_text(code.lstrip(), encoding="utf-8")
            total += 1
            g = subprocess.run([str(BIN), "-grammar", str(p)], capture_output=True, text=True, timeout=30)
            r = subprocess.run([str(BIN), str(p)], capture_output=True, text=True, timeout=30)
            if g.returncode == 0 and r.returncode == 0 and r.stdout.strip() == expected_out:
                print(f"[PASS] pos/{name}")
                passed += 1
            else:
                print(
                    f"[FAIL] pos/{name}: g={g.returncode} {g.stdout}{g.stderr} "
                    f"r={r.returncode} out={r.stdout.strip()!r} expected={expected_out!r} err={r.stderr}",
                    file=sys.stderr,
                )

        for name, code, expected_err in NEGATIVE_CASES:
            p = Path(td) / f"{name}.nva"
            p.write_text(code.lstrip(), encoding="utf-8")
            total += 1
            g = subprocess.run([str(BIN), "-grammar", str(p)], capture_output=True, text=True, timeout=30)
            combined = g.stdout + g.stderr
            if g.returncode != 0 and expected_err in combined:
                print(f"[PASS] neg/{name}")
                passed += 1
            else:
                print(
                    f"[FAIL] neg/{name}: rc={g.returncode} expected={expected_err!r} got:\n{combined}",
                    file=sys.stderr,
                )

    print(f"\n[SUMMARY] G006 suite: {passed}/{total}")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
