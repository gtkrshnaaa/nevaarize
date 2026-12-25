#!/usr/bin/env python3
"""Verify source-located and bounded runtime diagnostics across execution modes."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).resolve().parent / "fixtures"
MODES = (
    ("release", []),
    ("no-opt", ["--jit-no-opt"]),
    ("eval", ["--eval-oracle"]),
)

passed = 0
total = 0


def check(condition: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if condition:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def run_case(binary: Path, flags: list[str], fixture: str,
             extra_env: dict[str, str] | None = None) -> tuple[int, str]:
    env = dict(os.environ)
    if extra_env:
        env.update(extra_env)
    path = FIXTURES / fixture
    try:
        proc = subprocess.run(
            [str(binary), *flags, str(path)],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=12,
        )
        return proc.returncode, proc.stdout + proc.stderr
    except subprocess.TimeoutExpired:
        return -99, "TIMEOUT"


def trace_count(text: str) -> int:
    return sum(1 for line in text.splitlines() if line.strip().startswith("at "))


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize diagnostics tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    for mode, flags in MODES:
        secret = "diagnostic-secret-value-9182"
        rc, out = run_case(binary, flags, "nested.nva",
                           {"NEVAARIZE_DIAGNOSTIC_SECRET": secret})
        detail = f"rc={rc} out={out[:500]!r}"
        check(
            rc == 1
            and "Division by zero" in out
            and "at inner (" in out
            and "at outer (" in out
            and "at <top-level> (" in out
            and "nested.nva:2:" in out
            and "nested.nva:6:" in out
            and "nested.nva:10:" in out
            and trace_count(out) <= 16
            and secret not in out,
            f"nested call stack and secret redaction {mode}",
            detail,
        )

        rc, out = run_case(binary, flags, "throw.nva")
        detail = f"rc={rc} out={out[:500]!r}"
        check(
            rc == 1
            and "Unhandled Exception: boom-value" in out
            and out.count("at throwDeep (") == 2
            and "at throwOuter (" in out
            and "at <top-level> (" in out
            and trace_count(out) <= 16,
            f"exception propagation stack {mode}",
            detail,
        )

        rc, out = run_case(binary, flags, "async.nva")
        detail = f"rc={rc} out={out[:500]!r}"
        check(
            rc == 1
            and "Division by zero" in out
            and "at asyncBoom (" in out
            and "at <top-level> (" in out
            and "async.nva:2:" in out
            and trace_count(out) <= 16,
            f"async worker and await stack {mode}",
            detail,
        )

        rc, out = run_case(binary, flags, "import_main.nva")
        detail = f"rc={rc} out={out[:500]!r}"
        check(
            rc == 1
            and "Division by zero" in out
            and "importedBoom (" in out
            and "import_mod.nva:2:" in out
            and "import_main.nva:4:" in out
            and trace_count(out) <= 16,
            f"import boundary stack {mode}",
            detail,
        )

        rc, out = run_case(binary, flags, "recursion.nva")
        detail = f"rc={rc} bytes={len(out)} out={out[:500]!r}"
        check(
            rc == 1
            and "Maximum call stack depth exceeded" in out
            and "Core Panic" not in out
            and len(out) < 4096
            and trace_count(out) <= 16
            and (mode != "eval" or "at recurseForever (" in out),
            f"recursion overflow bounded diagnostic {mode}",
            detail,
        )

        rc, out = run_case(binary, flags, "undefined.nva")
        detail = f"rc={rc} out={out[:500]!r}"
        check(
            rc == 1
            and "Undefined variable: missingVariable" in out
            and "undefined.nva:2:" in out,
            f"undefined variable source location {mode}",
            detail,
        )

    print("=" * 80)
    print(f"Summary: {passed}/{total} diagnostics checks passed")
    if passed == total:
        print(f"[PASS] diagnostics suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] diagnostics suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
