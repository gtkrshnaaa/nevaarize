#!/usr/bin/env python3
"""Systematic deterministic allocation fault-injection sweep.

Debug, ASan, UBSan, and stress-GC binaries honor NEVAARIZE_FAIL_ALLOC_AT=N by
failing the Nth thread-local GC allocation without entering the allocator.
This runner sweeps every allocation index for engine stability fixtures and
requires clean catchable or uncaught resource failures with no engine faults,
signals, or sanitizer leaks. Release binaries must ignore the debug variable so
the hot path stays unchanged.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run_stability import (  # noqa: E402
    ASAN_ENV,
    ENGINE_FAULT_MARKERS,
    ROOT,
    STRESS_ENV,
    VALID,
    VALID_MARKERS,
    RESOURCE,
)

BRIDGE_FIXTURE = ROOT / "tests" / "torture" / "bridge_hardening_torture.nva"
SWEEP_FIXTURES = [
    *[VALID / name for name in VALID_MARKERS],
    RESOURCE / "01-oom-catch.nva",
    BRIDGE_FIXTURE,
]
EXPECTED_MARKERS = {
    **VALID_MARKERS,
    "01-oom-catch.nva": "[PASS] stability-resource-catch",
    BRIDGE_FIXTURE.name: "[PASS] bridge-hardening",
}


def run_fixture(
    binary: Path,
    fixture: Path,
    env_extra: dict[str, str],
    timeout: int = 30,
) -> tuple[int, str, str, bool]:
    env = os.environ.copy()
    env.update(env_extra)
    try:
        proc = subprocess.run(
            [str(binary), str(fixture)],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return 124, "", "timeout", True
    return proc.returncode, proc.stdout, proc.stderr, False


def engine_fault(rc: int, out: str, err: str, timed_out: bool) -> str:
    if timed_out:
        return "timed out"
    combined = out + "\n" + err
    for marker in ENGINE_FAULT_MARKERS:
        if marker in combined:
            return f"engine fault marker: {marker}"
    if rc < 0:
        return f"terminated by signal {-rc}"
    if rc >= 128:
        return f"shell-style signal exit {rc}"
    return ""


def is_clean_oom_failure(out: str, err: str) -> bool:
    combined = (out + "\n" + err).lower()
    return "out of memory" in combined


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize allocation fault-injection sweep")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--stress-bin", default="./bin/nevaarize-stress-gc")
    parser.add_argument("--asan-bin", default="./bin/nevaarize-asan")
    parser.add_argument("--ubsan-bin", default="./bin/nevaarize-ubsan")
    parser.add_argument("--max-index", type=int, default=32)
    args = parser.parse_args()

    def resolve(path: str) -> Path:
        candidate = Path(path)
        if not candidate.is_absolute():
            candidate = ROOT / candidate
        return candidate

    release_bin = resolve(args.bin)
    stress_bin = resolve(args.stress_bin)
    asan_bin = resolve(args.asan_bin)
    ubsan_bin = resolve(args.ubsan_bin)
    for path in (release_bin, stress_bin, asan_bin, ubsan_bin):
        if not path.exists():
            print(f"[x] Missing fault-injection binary: {path}", file=sys.stderr)
            return 1

    errors: list[str] = []
    total_checks = 0
    triggered = 0

    # Release must ignore the debug-only injection variable.
    release_fixture = VALID / "01-core-semantics.nva"
    rc, out, err, timed_out = run_fixture(
        release_bin, release_fixture, {"NEVAARIZE_FAIL_ALLOC_AT": "1"})
    total_checks += 1
    fault = engine_fault(rc, out, err, timed_out)
    if fault or rc != 0 or "[PASS] stability-core" not in out or "[FAIL]" in out + err:
        errors.append(f"release ignored injection failed: fault={fault} rc={rc} out={out[-160:]!r}")

    for fixture in SWEEP_FIXTURES:
        marker = EXPECTED_MARKERS[fixture.name]
        base_env = {"NEVAARIZE_MAX_MEMORY_BYTES": "786432"} if fixture.name == "01-oom-catch.nva" else {}
        fixture_triggered = 0
        fixture_passed = 0
        fixture_caught = 0
        for index in range(1, args.max_index + 1):
            total_checks += 1
            env_extra = {**base_env, "NEVAARIZE_FAIL_ALLOC_AT": str(index), **ASAN_ENV}
            rc, out, err, timed_out = run_fixture(asan_bin, fixture, env_extra)
            fault = engine_fault(rc, out, err, timed_out)
            if fault:
                errors.append(
                    f"{fixture.name} fail-at={index} (asan): {fault}; "
                    f"output={(out + err)[-220:]!r}"
                )
                continue
            if rc == 0 and marker in out and "[FAIL]" not in out + err:
                fixture_passed += 1
                if "[PASS]" in out and "result-catch" in marker:
                    fixture_caught += 1
                continue
            if 0 < rc < 128 and is_clean_oom_failure(out, err):
                fixture_triggered += 1
                triggered += 1
                continue
            errors.append(
                f"{fixture.name} fail-at={index} (asan) unexpected exit={rc}: "
                f"output={(out + err)[-220:]!r}"
            )
        if fixture.name != "01-oom-catch.nva" and fixture_triggered == 0 and fixture_passed == args.max_index:
            errors.append(
                f"{fixture.name}: no allocation failure triggered in "
                f"1..{args.max_index}; fault injection appears inactive"
            )
        print(
            f"[INFO] fault sweep {fixture.name}: indices=1..{args.max_index} "
            f"clean_oom={fixture_triggered} normal_pass={fixture_passed}"
        )

    # Verify injection also works in the stress-GC debug binary without engine faults.
    stress_fixture = VALID / "04-gc-churn.nva"
    rc, out, err, timed_out = run_fixture(
        stress_bin, stress_fixture,
        {"NEVAARIZE_FAIL_ALLOC_AT": "8", **STRESS_ENV})
    total_checks += 1
    fault = engine_fault(rc, out, err, timed_out)
    stress_ok = fault == "" and (
        (rc == 0 and "[PASS] stability-gc" in out and "[FAIL]" not in out + err) or
        (0 < rc < 128 and is_clean_oom_failure(out, err))
    )
    if not stress_ok:
        errors.append(
            f"stress-gc injection check failed: fault={fault} rc={rc} "
            f"output={(out + err)[-220:]!r}"
        )

    # Verify UBSan debug binary also carries the injection path cleanly.
    rc, out, err, timed_out = run_fixture(
        ubsan_bin, release_fixture, {"NEVAARIZE_FAIL_ALLOC_AT": "1"})
    total_checks += 1
    fault = engine_fault(rc, out, err, timed_out)
    ubsan_ok = fault == "" and (
        (rc == 0 and "[PASS] stability-core" in out and "[FAIL]" not in out + err) or
        (0 < rc < 128 and is_clean_oom_failure(out, err))
    )
    if not ubsan_ok:
        errors.append(
            f"ubsan injection check failed: fault={fault} rc={rc} "
            f"output={(out + err)[-220:]!r}"
        )

    if errors:
        for error in errors:
            print(f"[FAIL] allocation fault injection: {error}", file=sys.stderr)
        return 1
    print(
        f"[PASS] allocation fault injection: {total_checks} sweep checks passed; "
        f"{triggered} clean OOM failures across {len(SWEEP_FIXTURES)} fixtures"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
