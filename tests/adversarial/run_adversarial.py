#!/usr/bin/env python3
"""Adversarial boundary matrix for Nevaarize execution modes.

Runs deterministic programs covering block-loop boundaries (0, 1, 63, 64, 65,
127, 128, 129), packed arrays, forwarded aliases, map churn, struct loops,
exception unwinding, numeric wrap, shifts, and catchable traps across the
optimized JIT, no-opt JIT, reference evaluator, and optional stress-GC binary.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

BOUNDARIES = [0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129]


def expected_for(n: int) -> list[str]:
    int_sum = sum(i * 3 - 7 for i in range(n))
    str_len = n
    if n == 0:
        pack = 0
        alias = 0
    else:
        first = -1
        last = (n - 1) * 2 - 1
        pack = n * 1000 + first * 10 + last
        alias = n * 100 + n * 10 + (n - 1) + 0
    cell_total = 0
    c_v = 0
    for i in range(n):
        c_v = i * 5
        cell_total += c_v + 1
    cell_total += c_v
    map_total = sum(i * 3 for i in range(n)) + n
    exc_total = 0
    for i in range(n):
        if i % 3 == 0:
            exc_total += 0 + 1 + 10
        else:
            exc_total += i + 10
    return [
        f"int {n} {int_sum}",
        f"str {n} {str_len}",
        f"pack {n} {pack}",
        f"alias {n} {alias}",
        f"cell {n} {cell_total}",
        f"map {n} {map_total}",
        f"exc {n} {exc_total}",
    ]


def build_boundary_program() -> tuple[str, str]:
    lines = [
        "function intSum(n) {",
        "    i = 0",
        "    s = 0",
        "    while (i < n) {",
        "        s = s + (i * 3 - 7)",
        "        i = i + 1",
        "    }",
        "    return s",
        "}",
        "function strAppend(n) {",
        '    s = ""',
        "    i = 0",
        "    while (i < n) {",
        '        s = s + "a"',
        "        i = i + 1",
        "    }",
        "    return len(s)",
        "}",
        "function packPush(n) {",
        "    a = []",
        "    i = 0",
        "    while (i < n) {",
        "        a.push(i * 2 - 1)",
        "        i = i + 1",
        "    }",
        "    if (n == 0) { return 0 }",
        "    return a.size() * 1000 + a[0] * 10 + a[n - 1]",
        "}",
        "function aliasGrow(n) {",
        "    a = []",
        "    b = a",
        "    i = 0",
        "    while (i < n) {",
        "        a.push(i)",
        "        i = i + 1",
        "    }",
        "    if (n == 0) { return b.size() }",
        "    return b.size() * 100 + a.size() * 10 + b[n - 1] + a[0]",
        "}",
        "struct Cell { v, t }",
        "function cellLoop(n) {",
        "    c = Cell(0, 1)",
        "    total = 0",
        "    i = 0",
        "    while (i < n) {",
        "        c.v = i * 5",
        "        total = total + c.v + c.t",
        "        i = i + 1",
        "    }",
        "    return total + c.v",
        "}",
        "function mapChurn(n) {",
        "    m = {}",
        "    i = 0",
        "    while (i < n) {",
        '        m["k" + i] = i * 3',
        "        i = i + 1",
        "    }",
        "    total = 0",
        "    i = 0",
        "    while (i < n) {",
        '        total = total + m["k" + i]',
        "        i = i + 1",
        "    }",
        "    return total + m.size()",
        "}",
        "function excLoop(n) {",
        "    total = 0",
        "    i = 0",
        "    while (i < n) {",
        "        try {",
        '            if (i % 3 == 0) { throw "boom" }',
        "            total = total + i",
        "        } catch (e) {",
        "            total = total + 1",
        "        } finally {",
        "            total = total + 10",
        "        }",
        "        i = i + 1",
        "    }",
        "    return total",
        "}",
    ]
    expected: list[str] = []
    for n in BOUNDARIES:
        lines.extend([
            f'print("int", {n}, intSum({n}))',
            f'print("str", {n}, strAppend({n}))',
            f'print("pack", {n}, packPush({n}))',
            f'print("alias", {n}, aliasGrow({n}))',
            f'print("cell", {n}, cellLoop({n}))',
            f'print("map", {n}, mapChurn({n}))',
            f'print("exc", {n}, excLoop({n}))',
        ])
        expected.extend(expected_for(n))
    return "\n".join(lines) + "\n", "\n".join(expected) + "\n"


def build_container_program() -> tuple[str, str]:
    source = """function mapAlias(n) {
    m = {}
    alias = m
    i = 0
    while (i < n) {
        m["k" + i] = i * 7
        i = i + 1
    }
    total = alias.size()
    i = 0
    while (i < n) {
        total = total + alias["k" + i]
        i = i + 1
    }
    return total
}
function mixedArray(n) {
    a = []
    b = a
    i = 0
    while (i < n) {
        if (i % 2 == 0) {
            a.push(i)
        } else {
            a.push("v" + i)
        }
        i = i + 1
    }
    if (n == 0) { return b.size() }
    if (b.size() != a.size()) { return -1 }
    if (n % 2 == 0) {
        return len(b[n - 1])
    }
    return b[n - 1]
}
for (n in [0, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 128, 129]) {
    print("mapAlias", n, mapAlias(n))
    print("mixed", n, mixedArray(n))
}
"""
    expected_lines = []
    for n in [0, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 128, 129]:
        map_alias = n + sum(i * 7 for i in range(n))
        if n == 0:
            mixed = 0
        elif n % 2 == 0:
            mixed = 1 + len(str(n - 1))
        else:
            mixed = n - 1
        expected_lines.append(f"mapAlias {n} {map_alias}")
        expected_lines.append(f"mixed {n} {mixed}")
    return source, "\n".join(expected_lines) + "\n"


def build_float_contract_program() -> tuple[str, str]:
    source = """limit = 1000
val = 1.0
i = 0
while (i < limit) {
    val = val + 0.00000000000000001
    i = i + 1
}
print((val - 1.0) * 10000000000000000.0)
limit2 = 8
val2 = 0.0
j = 0
while (j < limit2) {
    val2 = val2 + 0.5
    j = j + 1
}
print(val2)
"""
    val = 1.0
    for _ in range(1000):
        val += 1e-17
    val2 = 0.0
    for _ in range(8):
        val2 += 0.5
    expected = f"{(val - 1.0) * 1e16}\n{val2:.1f}\n"
    return source, expected


def build_numeric_program() -> tuple[str, str]:
    source = """maxInt = 9223372036854775807
minInt = -9223372036854775807 - 1
print(maxInt)
print(minInt)
print(maxInt + 1)
print(minInt - 1)
print(3037000500 * 3037000500)
print(-17 % 5)
print(17 % -5)
print(1 << 0)
print(1 << 63)
print(8 >> 2)
print(65 >> 63)
divCaught = 0
try {
    z = 0
    bad = 100 / z
} catch (e) {
    divCaught = 1
}
print(divCaught)
ovCaught = 0
try {
    negOne = -1
    badOv = minInt / negOne
} catch (e) {
    ovCaught = 1
}
print(ovCaught)
modCaught = 0
try {
    badMod = minInt % -1
} catch (e) {
    modCaught = 1
}
print(modCaught)
negZero = -0.0
print(negZero == 0.0)
nanVal = 0.0 / 0.0
print(nanVal == nanVal)
print(nanVal != nanVal)
print(nanVal < 1.0)
print(nanVal > 1.0)
"""
    expected = """9223372036854775807
-9223372036854775808
-9223372036854775808
9223372036854775807
-9223372036709301616
-2
2
1
-9223372036854775808
2
0
1
1
1
1
0
1
0
0
"""
    return source, expected


def run_mode(binary: Path, args: list[str], script: Path, timeout: int = 90) -> tuple[int, str, str]:
    try:
        proc = subprocess.run([str(binary), *args, str(script)], capture_output=True, text=True, timeout=timeout)
        return proc.returncode, proc.stdout.replace("\r\n", "\n"), proc.stderr
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def check_program(name: str, source: str, expected: str, modes: list[tuple[str, Path, list[str]]], tmp: Path) -> int:
    script = tmp / f"{name}.nva"
    script.write_text(source, encoding="utf-8")
    failures = 0
    for label, binary, args in modes:
        rc, out, err = run_mode(binary, args, script)
        if rc != 0 or out != expected:
            failures += 1
            print(f"[FAIL] {name} [{label}] rc={rc}")
            if out != expected:
                exp_lines = expected.splitlines()
                act_lines = out.splitlines()
                for idx in range(max(len(exp_lines), len(act_lines))):
                    e = exp_lines[idx] if idx < len(exp_lines) else "<missing>"
                    a = act_lines[idx] if idx < len(act_lines) else "<missing>"
                    if e != a:
                        print(f"       line {idx + 1}: expected={e!r} actual={a!r}")
                        break
            if err:
                print(f"       stderr={err.strip()[:400]!r}")
        else:
            print(f"[PASS] {name} [{label}]")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize adversarial boundary matrix")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--no-opt-bin", default=None)
    parser.add_argument("--stress-bin", default=None)
    parser.add_argument("--verify-jit", action="store_true", help="Also run --verify-jit parity on the integer-only boundary program")
    args = parser.parse_args()

    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1
    no_opt_binary = Path(args.no_opt_bin) if args.no_opt_bin else binary
    modes = [
        ("jit-opt", binary, []),
        ("jit-no-opt", no_opt_binary, ["--jit-no-opt"]),
        ("eval-oracle", binary, ["--eval-oracle"]),
    ]
    if args.stress_bin:
        stress = Path(args.stress_bin)
        if not stress.exists():
            print(f"[x] Stress binary not found: {stress}", file=sys.stderr)
            return 1
        modes.append(("stress-gc", stress, []))

    failures = 0
    with tempfile.TemporaryDirectory(prefix="nevaarize-adversarial-") as tmpdir:
        tmp = Path(tmpdir)
        boundary_source, boundary_expected = build_boundary_program()
        container_source, container_expected = build_container_program()
        numeric_source, numeric_expected = build_numeric_program()
        float_source, float_expected = build_float_contract_program()
        failures += check_program("boundary-matrix", boundary_source, boundary_expected, modes, tmp)
        failures += check_program("container-aliases", container_source, container_expected, modes, tmp)
        failures += check_program("float-contract", float_source, float_expected, modes, tmp)
        failures += check_program("numeric-boundaries", numeric_source, numeric_expected, modes, tmp)
        if args.verify_jit:
            script = tmp / "numeric-boundaries.nva"
            rc, out, err = run_mode(binary, ["--verify-jit"], script)
            if rc != 0 or "[PASS] verify-jit" not in out:
                failures += 1
                print(f"[FAIL] verify-jit parity rc={rc} out={out.strip()[:200]!r} err={err.strip()[:200]!r}")
            else:
                print("[PASS] verify-jit parity")
    if failures:
        print(f"[FAIL] adversarial matrix: {failures} mismatches")
        return 1
    print(f"[PASS] adversarial matrix: {len(modes) * 4} mode-program checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
