#!/usr/bin/env python3
"""
Nevaarize Automated Test Runner.
Verifies exact exit codes, stdout/stderr expectations, and negative contracts
for golden, negative, and combinatorial torture suites.
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path


def parse_directives(nva_path: Path) -> dict:
    directives = {
        "expect_exit": 0,
        "expect_nonzero": False,
        "expect_contains": [],
        "expect_not_contains": [],
        "expect_err_contains": [],
        "expect_exact_out": None,
        "timeout": 30,
    }

    expected_file = nva_path.with_suffix(".expected")
    if expected_file.exists():
        directives["expect_exact_out"] = expected_file.read_text(encoding="utf-8")

    exact_lines = []
    reading_exact = False

    for raw_line in nva_path.read_text(encoding="utf-8").splitlines():
        stripped = raw_line.strip()
        if reading_exact:
            if stripped.startswith("// |"):
                line_val = stripped[4:]
                if line_val.startswith(" "):
                    line_val = line_val[1:]
                exact_lines.append(line_val)
                continue
            else:
                reading_exact = False

        if stripped.startswith("// EXPECT_EXIT:"):
            val = stripped.split(":", 1)[1].strip()
            if val.lower() == "nonzero":
                directives["expect_nonzero"] = True
                directives["expect_exit"] = None
            else:
                directives["expect_exit"] = int(val)
        elif stripped.startswith("// EXPECT_CONTAINS:"):
            directives["expect_contains"].append(stripped.split(":", 1)[1].strip())
        elif stripped.startswith("// EXPECT_NOT_CONTAINS:"):
            directives["expect_not_contains"].append(stripped.split(":", 1)[1].strip())
        elif stripped.startswith("// EXPECT_ERR_CONTAINS:"):
            directives["expect_err_contains"].append(stripped.split(":", 1)[1].strip())
        elif stripped.startswith("// TIMEOUT:"):
            directives["timeout"] = int(stripped.split(":", 1)[1].strip())
        elif stripped == "// EXPECT_EXACT_OUT:":
            reading_exact = True

    if exact_lines and directives["expect_exact_out"] is None:
        directives["expect_exact_out"] = "\n".join(exact_lines) + "\n"

    return directives


def run_test_file(binary: Path, nva_path: Path, suite: str) -> tuple[bool, str, float]:
    spec = parse_directives(nva_path)
    t0 = time.monotonic()
    try:
        proc = subprocess.run(
            [str(binary), str(nva_path)],
            capture_output=True,
            text=True,
            timeout=spec["timeout"],
        )
    except subprocess.TimeoutExpired:
        dt = time.monotonic() - t0
        return False, f"TIMEOUT after {spec['timeout']}s", dt

    dt = time.monotonic() - t0
    stdout = proc.stdout.replace("\r\n", "\n")
    stderr = proc.stderr.replace("\r\n", "\n")
    combined = stdout + "\n" + stderr

    # Default negative suite contract expects non-zero exit if EXPECT_EXIT was not overridden
    if suite == "negative" and not spec["expect_nonzero"] and spec["expect_exit"] == 0:
        spec["expect_nonzero"] = True
        spec["expect_exit"] = None

    if spec["expect_nonzero"]:
        if proc.returncode == 0:
            return False, f"expected non-zero exit code, got 0 (stdout={stdout!r})", dt
        if proc.returncode < 0 or proc.returncode >= 128:
            return False, f"crashed with signal/exit {proc.returncode} (stderr={stderr!r})", dt
    else:
        if proc.returncode != spec["expect_exit"]:
            return (
                False,
                f"expected exit {spec['expect_exit']}, got {proc.returncode}\nstdout: {stdout}\nstderr: {stderr}",
                dt,
            )

    if spec["expect_exact_out"] is not None:
        expected = spec["expect_exact_out"].replace("\r\n", "\n")
        if stdout != expected:
            return (
                False,
                f"stdout mismatch:\n--- expected ---\n{expected}--- actual ---\n{stdout}",
                dt,
            )

    for needle in spec["expect_contains"]:
        if needle not in stdout:
            return False, f"stdout missing {needle!r}\nactual stdout:\n{stdout}", dt

    for forbidden in spec["expect_not_contains"]:
        if forbidden in combined:
            return False, f"output contained forbidden text {forbidden!r}\noutput:\n{combined}", dt

    for err_needle in spec["expect_err_contains"]:
        if err_needle not in combined:
            return False, f"error output missing {err_needle!r}\nactual stderr:\n{stderr}\nactual stdout:\n{stdout}", dt

    return True, "OK", dt


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize automated verification runner")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    parser.add_argument(
        "--suite",
        action="append",
        choices=["golden", "negative", "torture"],
        help="Suites to execute (defaults to all three)",
    )
    args = parser.parse_args()

    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    suites = args.suite if args.suite else ["golden", "negative", "torture"]
    root = Path(__file__).resolve().parent

    total = 0
    passed = 0
    failures = []

    for suite in suites:
        suite_dir = root / suite
        if not suite_dir.exists():
            print(f"[!] Suite directory missing: {suite_dir}")
            continue

        files = [f for f in sorted(suite_dir.rglob("*.nva")) if "modules" not in f.parts]
        print(f"=== Running suite: {suite} ({len(files)} tests) with {binary} ===")
        for f in files:
            total += 1
            ok, msg, dt = run_test_file(binary, f, suite)
            rel = f.relative_to(root.parent)
            if ok:
                passed += 1
                print(f"[PASS] {rel} ({dt * 1000:.1f} ms)")
            else:
                failures.append((rel, msg))
                print(f"[FAIL] {rel} ({dt * 1000:.1f} ms)")
                print(f"       {msg.replace(chr(10), chr(10) + '       ')}")

    print("================================================================================")
    print(f"Summary: {passed}/{total} passed, {len(failures)} failed.")
    if failures:
        print("Failed tests:")
        for rel, _ in failures:
            print(f"  - {rel}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
