#!/usr/bin/env python3
"""Deterministic orchestrator stdlib verification runner."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURE_DIR = Path(__file__).resolve().parent / "fixtures"

MODES = (
    ("release", []),
    ("no-opt", ["--jit-no-opt"]),
    ("eval", ["--eval-oracle"]),
)

POLICY_ENV = {
    "NEVAARIZE_ORCHESTRATOR_MAX_JOBS": "1",
    "NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES": "64",
    "NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS": "400",
    "NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS": "60",
}

FIXTURES = (
    ("core", "core.nva", "[PASS] orchestrator-core-done", {}),
    ("signals", "signals.nva", "[PASS] orchestrator-signals-done", {}),
    ("policy", "policy.nva", "[PASS] orchestrator-policy-done", POLICY_ENV),
    ("capabilities", "capabilities.nva", "[PASS] orchestrator-capabilities-done", {}),
)


def run_command(binary: Path, args: list[str], env_extra: dict[str, str] | None,
                timeout: int = 30) -> tuple[int, str, str]:
    env = dict(os.environ)
    env.setdefault("NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL", "1")
    if env_extra:
        env.update(env_extra)
    proc = subprocess.run(
        [str(binary), *args],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    return proc.returncode, proc.stdout, proc.stderr


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize orchestrator stdlib tests")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    total = 0
    passed = 0
    failures: list[str] = []

    for name, filename, done_marker, env_extra in FIXTURES:
        fixture = FIXTURE_DIR / filename
        total += 1
        rc, stdout, stderr = run_command(binary, ["-grammar", str(fixture)], None)
        grammar_ok = rc == 0 and "0 errors" in stdout and "error [" not in stdout
        if grammar_ok:
            passed += 1
            print(f"[PASS] {name} grammar")
        else:
            failures.append(f"{name} grammar rc={rc} stdout={stdout[-800:]} stderr={stderr[-400:]}")
            print(f"[FAIL] {name} grammar")

        baseline_stdout: str | None = None
        for mode_name, mode_flags in MODES:
            total += 1
            rc, stdout, stderr = run_command(binary, [*mode_flags, str(fixture)], env_extra)
            ok = (
                rc == 0
                and "[FAIL]" not in stdout
                and "[FAIL]" not in stderr
                and done_marker in stdout
            )
            if ok and baseline_stdout is None:
                baseline_stdout = stdout
            elif ok and baseline_stdout is not None and stdout != baseline_stdout:
                ok = False
                failures.append(
                    f"{name} {mode_name} stdout mismatch\n"
                    f"baseline: {baseline_stdout}\nactual: {stdout}"
                )
            if ok:
                passed += 1
                print(f"[PASS] {name} {mode_name}")
            else:
                if not any(item.startswith(f"{name} {mode_name}") for item in failures):
                    failures.append(
                        f"{name} {mode_name} rc={rc} stdout={stdout[-1200:]} stderr={stderr[-600:]}"
                    )
                print(f"[FAIL] {name} {mode_name}")

    total += 1
    core_fixture = FIXTURE_DIR / "core.nva"
    rc, stdout, stderr = run_command(binary, ["--verify-jit", str(core_fixture)], None)
    if rc == 0 and "[FAIL]" not in stdout and "[FAIL]" not in stderr:
        passed += 1
        print("[PASS] core verify-jit")
    else:
        failures.append(f"core verify-jit rc={rc} stdout={stdout[-800:]} stderr={stderr[-400:]}")
        print("[FAIL] core verify-jit")

    print("=" * 80)
    print(f"Summary: {passed}/{total} orchestrator checks passed")
    if failures:
        for failure in failures:
            print(f"  - {failure}")
        return 1
    print(f"[PASS] orchestrator suite: {passed}/{total} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
