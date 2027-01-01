#!/usr/bin/env python3
"""Validate strict-default, verified checksum, resource, and opt-in benchmark contracts."""

from __future__ import annotations

import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BENCH_SCRIPT = ROOT / "benchmarks/languagebench" / "benchNevaarize.nva"
VERIFIED_SCRIPT = ROOT / "benchmarks/languagebench" / "benchVerified.nva"
CATEGORIES = ("Integer Add", "Double Arith", "String Concat", "Array Push", "Struct Access")
VERIFIED_CATEGORIES = (
    "Integer Add",
    "Double Arith",
    "String Concat",
    "String Append",
    "Array Push",
    "Struct Access",
    "Map Ops",
    "Async Tasks",
    "Call Recursion",
    "GC Churn",
)
VERIFIED_CHECKS = (
    "intAdd",
    "doubleArith",
    "stringConcat",
    "stringAppend",
    "arrayPush",
    "structAccess",
    "mapOps",
    "asyncTasks",
    "callRecursion",
    "gcChurn",
)
DEFAULT_MIN_OPS = {
    "Integer Add": 100_000_000.0,
    "Double Arith": 100_000_000.0,
    "String Concat": 1_000.0,
    "String Append": 500_000.0,
    "Array Push": 50_000_000.0,
    "Struct Access": 1_000_000.0,
    "Map Ops": 500_000.0,
    "Async Tasks": 50_000.0,
    "Call Recursion": 1_000_000.0,
    "GC Churn": 1_000_000.0,
}
DEFAULT_MAX_RSS_KB = 131072
LINE_PATTERN = re.compile(
    r"^\s*(Integer Add|Double Arith|String Concat|String Append|Array Push|Struct Access|Map Ops|Async Tasks|Call Recursion|GC Churn)"
    r"\s+\|\s+([0-9]+(?:\.[0-9]+)?)\s+ops/sec"
    r"\s+\|\s+([0-9]+(?:\.[0-9]+)?)\s*s\s*$"
)
METRIC_PATTERN = re.compile(r"^__METRIC__\s+([0-9.]+)\s+([0-9]+)\s*$", re.MULTILINE)


def env_min_ops(category: str) -> float:
    key = "NEVAARIZE_PERF_MIN_" + category.upper().replace(" ", "_")
    raw = os.environ.get(key, "")
    if raw:
        return float(raw)
    return DEFAULT_MIN_OPS[category]


def parse_metrics(stdout: str, categories: tuple[str, ...]) -> tuple[dict[str, tuple[float, float]], str | None]:
    parsed: dict[str, tuple[float, float]] = {}
    for line in stdout.splitlines():
        match = LINE_PATTERN.match(line)
        if not match:
            continue
        category = match.group(1)
        ops = float(match.group(2))
        seconds = float(match.group(3))
        if category not in categories:
            return {}, f"unexpected category {category}"
        if category in parsed:
            return {}, f"duplicate category {category}"
        if not math.isfinite(ops) or ops <= 0.0:
            return {}, f"invalid ops/sec for {category}: {ops}"
        if not math.isfinite(seconds) or seconds <= 0.0:
            return {}, f"invalid seconds for {category}: {seconds}"
        parsed[category] = (ops, seconds)
    missing = [category for category in categories if category not in parsed]
    if missing:
        return {}, f"missing categories: {', '.join(missing)}"
    return parsed, None


def run_command(binary: Path, script: Path, env: dict[str, str], measure_rss: bool) -> tuple[subprocess.CompletedProcess | None, str | None]:
    cmd = [str(binary), str(script)]
    time_bin = shutil.which("time") if measure_rss else None
    if measure_rss and not time_bin:
        return None, "time utility unavailable for RSS measurement"
    if time_bin:
        cmd = [time_bin, "-f", "__METRIC__ %e %M", str(binary), str(script)]
    try:
        proc = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True, timeout=90)
    except subprocess.TimeoutExpired:
        return None, "benchmark timed out"
    return proc, None


def run_benchmark(binary: Path, reassociation: bool) -> tuple[bool, str]:
    env = dict(os.environ)
    if reassociation:
        env["NEVAARIZE_FLOAT_REASSOC"] = "1"
    else:
        env.pop("NEVAARIZE_FLOAT_REASSOC", None)
    start = time.monotonic()
    proc, error = run_command(binary, BENCH_SCRIPT, env, measure_rss=False)
    elapsed = time.monotonic() - start
    if error or proc is None:
        return False, error or "benchmark did not run"
    if proc.returncode != 0:
        return False, f"rc={proc.returncode} stderr={proc.stderr[-240:]!r}"
    if "[FAIL]" in proc.stdout or "[FAIL]" in proc.stderr:
        return False, f"failure marker in output: {proc.stdout[-240:]!r}"
    parsed, parse_error = parse_metrics(proc.stdout, CATEGORIES)
    if parse_error:
        return False, parse_error
    if len(parsed) != len(CATEGORIES):
        return False, f"unexpected category count {len(parsed)}"
    return True, f"categories={len(parsed)} elapsed={elapsed:.3f}s"


def run_verified_benchmark(binary: Path) -> tuple[bool, str]:
    env = dict(os.environ)
    env.pop("NEVAARIZE_FLOAT_REASSOC", None)
    start = time.monotonic()
    proc, error = run_command(binary, VERIFIED_SCRIPT, env, measure_rss=True)
    elapsed = time.monotonic() - start
    if error or proc is None:
        return False, error or "verified benchmark did not run"
    if proc.returncode != 0:
        return False, f"rc={proc.returncode} stderr={proc.stderr[-240:]!r}"
    combined = proc.stdout + "\n" + proc.stderr
    if "[FAIL]" in combined:
        return False, f"checksum failure marker present: {combined[-320:]!r}"
    parsed, parse_error = parse_metrics(proc.stdout, VERIFIED_CATEGORIES)
    if parse_error:
        return False, parse_error
    for name in VERIFIED_CHECKS:
        if f"[PASS] verify {name} checksum=" not in proc.stdout:
            return False, f"missing verified checksum for {name}"
    for category, (ops, _) in parsed.items():
        floor = env_min_ops(category)
        if ops < floor:
            return False, f"{category} below floor: {ops:.1f} < {floor:.1f} ops/sec"
    metric = METRIC_PATTERN.search(proc.stderr)
    if not metric:
        return False, f"missing RSS measurement: {proc.stderr[-200:]!r}"
    rss_kb = int(metric.group(2))
    max_rss = int(os.environ.get("NEVAARIZE_PERF_MAX_RSS_KB", str(DEFAULT_MAX_RSS_KB)))
    if rss_kb > max_rss:
        return False, f"peak RSS above ceiling: {rss_kb} KB > {max_rss} KB"
    slowest = min(parsed.items(), key=lambda item: item[1][0])
    return True, (
        f"categories={len(parsed)} checksums={len(VERIFIED_CHECKS)} "
        f"slowest={slowest[0]}:{slowest[1][0]:.0f}ops/s rss={rss_kb}KB elapsed={elapsed:.3f}s"
    )



def run_compile_probe(binary: Path) -> tuple[bool, str]:
    env = dict(os.environ)
    env.pop("NEVAARIZE_FLOAT_REASSOC", None)
    probes = [
        ("startup", [str(binary), "--version"]),
        ("compile", [str(binary), str(ROOT / "examples" / "advanced.nva")]),
    ]
    details = []
    max_rss = int(os.environ.get("NEVAARIZE_PERF_MAX_COMPILE_RSS_KB", "65536"))
    max_seconds = float(os.environ.get("NEVAARIZE_PERF_MAX_COMPILE_SECONDS", "5.0"))
    for label, args in probes:
        time_bin = shutil.which("time")
        if not time_bin:
            return False, "time utility unavailable for compile probe"
        proc = subprocess.run(
            [time_bin, "-f", "__METRIC__ %e %M", *args],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=30,
        )
        if proc.returncode != 0:
            return False, f"{label} probe rc={proc.returncode} stderr={proc.stderr[-160:]!r}"
        metric = METRIC_PATTERN.search(proc.stderr)
        if not metric:
            return False, f"{label} probe missing metric"
        seconds = float(metric.group(1))
        rss_kb = int(metric.group(2))
        if rss_kb > max_rss:
            return False, f"{label} peak RSS {rss_kb} KB exceeds {max_rss} KB"
        if seconds > max_seconds:
            return False, f"{label} elapsed {seconds:.3f}s exceeds {max_seconds:.3f}s"
        details.append(f"{label}={seconds:.3f}s/{rss_kb}KB")
    return True, " ".join(details)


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
        (
            "verified benchmark passes checksums, throughput floors, and peak RSS ceiling",
            run_verified_benchmark(binary),
        ),
        (
            "startup and compile probe stay within latency and peak RSS ceilings",
            run_compile_probe(binary),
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
