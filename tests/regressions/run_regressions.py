#!/usr/bin/env python3
"""Permanent regression suite runner enforcing 3-way parity (JIT == no-opt == eval-oracle)."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REG_DIR = Path(__file__).resolve().parent


def run_mode(binary: Path, flags: list[str], script: Path, timeout: int = 30) -> str:
    proc = subprocess.run(
        [str(binary), *flags, str(script)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    if proc.returncode != 0:
        raise AssertionError(
            f"{script.name} failed in mode {flags or ['jit']} rc={proc.returncode}\n"
            f"stdout={proc.stdout}\nstderr={proc.stderr}"
        )
    return proc.stdout.strip()


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize permanent regression suite")
    parser.add_argument("--bin", default=str(ROOT / "bin" / "nevaarize"), help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.exists():
        print(f"[FAIL] binary not found: {binary}", file=sys.stderr)
        return 1

    cases = sorted(REG_DIR.glob("*.nva"))
    if not cases:
        print("[FAIL] no regression cases found", file=sys.stderr)
        return 1

    passed = 0
    for script in cases:
        exp_path = script.with_suffix(".expected")
        if not exp_path.exists():
            print(f"[FAIL] missing expected file for {script.name}: {exp_path.name}", file=sys.stderr)
            return 1
        expected = exp_path.read_text(encoding="utf-8").strip()
        jit_out = run_mode(binary, [], script)
        noopt_out = run_mode(binary, ["--jit-no-opt"], script)
        eval_out = run_mode(binary, ["--eval-oracle"], script)
        if jit_out != noopt_out or jit_out != eval_out:
            print(
                f"[FAIL] {script.name}: parity mismatch\n"
                f"  jit={jit_out!r}\n  noopt={noopt_out!r}\n  eval={eval_out!r}",
                file=sys.stderr,
            )
            return 1
        if jit_out != expected:
            print(
                f"[FAIL] {script.name}: output mismatch\n"
                f"  expected={expected!r}\n  actual={jit_out!r}",
                file=sys.stderr,
            )
            return 1
        print(f"[PASS] {script.stem} (jit == no-opt == eval-oracle)")
        passed += 1

    print(f"\n[SUMMARY] permanent regression suite: {passed}/{len(cases)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
