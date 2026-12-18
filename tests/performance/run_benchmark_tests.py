#!/usr/bin/env python3
"""Validate strict-default and opt-in Nevaarize benchmark contracts."""

from __future__ import annotations

import argparse
import math
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BENCH_SCRIPT = ROOT / "languagebench" / "bench_nevaarize.nva"
CATEGORIES = ("Integer Add", "Double Arith", "String Concat", "Array Push", "Struct Access")
LINE_PATTERN = re.compile(
    r"^\s*(Integer Add|Double Arith|String Concat|Array Push|Struct Access)"
    r"\s+\|\s+([0-9]+(?:\.[0-9]+)?)\s+ops/sec"
    r"\s+\|\s+([0-9]+(?:\.[0-9]+)?)\s*s\s*$"
)


def run_benchmark(binary: Path, reassociation: bool) -> tuple[bool, str]:
    env = dict(os.environ)
    if reassociation:
        env["NEVAARIZE_FLOAT_REASSOC"] = "1"
    else:
        env.pop("NEVAARIZE_FLOAT_REASSOC", None)
    start = time.monotonic()
    try:
        proc = subprocess.run(
            [str(binary), str(BENCH_SCRIPT)],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=60,
        )
    except subprocess.TimeoutExpired:
        return False, "benchmark timed out"
    elapsed = time.monotonic() - start
    if proc.returncode != 0:
        return False, f"rc={proc.returncode} stderr={proc.stderr[-240:]!r}"
    if "[FAIL]" in proc.stdout or "[FAIL]" in proc.stderr:
        return False, f"failure marker in output: {proc.stdout[-240:]!r}"
    parsed: dict[str, tuple[float, float]] = {}
    for line in proc.stdout.splitlines():
        match = LINE_PATTERN.match(line)
        if not match:
            continue
        category = match.group(1)
        ops = float(match.group(2))
        seconds = float(match.group(3))
        if category in parsed:
            return False, f"duplicate category {category}"
        if not math.isfinite(ops) or ops <= 0.0:
            return False, f"invalid ops/sec for {category}: {ops}"
        if not math.isfinite(seconds) or seconds <= 0.0:
            return False, f"invalid seconds for {category}: {seconds}"
        parsed[category] = (ops, seconds)
    missing = [category for category in CATEGORIES if category not in parsed]
    if missing:
        return False, f"missing categories: {', '.join(missing)}"
    if len(parsed) != len(CATEGORIES):
        return False, f"unexpected category count {len(parsed)}"
    return True, f"categories={len(parsed)} elapsed={elapsed:.3f}s"


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize benchmark contract checks.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    checks = [
        (
            "strict-default benchmark run emits finite metrics for all categories",
            run_benchmark(binary, reassociation=False),
        ),
        (
            "opt-in reassociation benchmark run emits finite metrics for all categories",
            run_benchmark(binary, reassociation=True),
        ),
    ]
    passed = 0
    for label, (ok, detail) in checks:
        if ok:
            passed += 1
            print(f"[PASS] {label} ({detail})")
        else:
            print(f"[FAIL] {label}: {detail}")

    print("=" * 80)
    print(f"Summary: {passed}/{len(checks)} performance benchmark checks passed")
    if passed == len(checks):
        print(f"[PASS] performance benchmark suite: {passed}/{len(checks)} checks passed")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
