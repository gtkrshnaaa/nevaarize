#!/usr/bin/env python3
"""Verify bounded regex stdlib behavior across execution modes."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROBE = ROOT / "tests" / "tooling" / "regex_probe.nva"
MODES = (("release", []), ("no-opt", ["--jit-no-opt"]), ("eval", ["--eval-oracle"]))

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


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize regex tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    baseline = None
    for mode, flags in MODES:
        proc = subprocess.run(
            [str(binary), *flags, str(PROBE)], cwd=ROOT,
            env=dict(os.environ), capture_output=True, text=True, timeout=15,
        )
        ok = proc.returncode == 0 and "[FAIL]" not in proc.stdout + proc.stderr
        check(ok and all(label in proc.stdout for label in (
            "valid-pattern", "invalid-pattern", "full-match", "substring-match",
            "find-substring", "replace-all", "step-budget-fail-closed", "regex-probe-done"
        )), f"regex bounded operations {mode}", (proc.stdout + proc.stderr)[-500:])
        if baseline is None:
            baseline = proc.stdout
        else:
            check(proc.stdout == baseline, f"regex mode parity {mode}", "stdout differed")

    print("=" * 80)
    print(f"Summary: {passed}/{total} regex checks passed")
    if passed == total:
        print(f"[PASS] regex suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] regex suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
