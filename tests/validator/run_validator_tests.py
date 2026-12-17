#!/usr/bin/env python3
"""Deterministic regression suite for the Nevaarize syntax validator."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ANSI_RE = re.compile(rb"\x1b\[[0-9;]*m")


def parse_exit_value(raw: str) -> str | int:
    value = raw.strip().lower()
    if value == "nonzero":
        return "nonzero"
    return int(value)


def parse_directives(data: bytes) -> dict:
    spec = {
        "mode": "both",
        "grammar_exit": 0,
        "run_exit": 0,
        "grammar_contains": [],
        "grammar_not_contains": [],
        "run_contains": [],
        "run_not_contains": [],
        "grammar_error_count": None,
        "timeout": 15,
    }
    text = data.decode("latin-1")
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped.startswith("// VALIDATOR_"):
            continue
        directive, _, value = stripped[3:].partition(":")
        directive = directive.strip()
        value = value.strip()
        if directive == "VALIDATOR_MODE":
            spec["mode"] = value
        elif directive == "VALIDATOR_GRAMMAR_EXIT":
            spec["grammar_exit"] = parse_exit_value(value)
        elif directive == "VALIDATOR_RUN_EXIT":
            spec["run_exit"] = parse_exit_value(value)
        elif directive == "VALIDATOR_GRAMMAR_CONTAINS":
            spec["grammar_contains"].append(value)
        elif directive == "VALIDATOR_GRAMMAR_NOT_CONTAINS":
            spec["grammar_not_contains"].append(value)
        elif directive == "VALIDATOR_RUN_CONTAINS":
            spec["run_contains"].append(value)
        elif directive == "VALIDATOR_RUN_NOT_CONTAINS":
            spec["run_not_contains"].append(value)
        elif directive == "VALIDATOR_GRAMMAR_ERROR_COUNT":
            spec["grammar_error_count"] = int(value)
        elif directive == "VALIDATOR_TIMEOUT":
            spec["timeout"] = int(value)
    return spec


def check_exit(returncode: int, expected: str | int, label: str) -> str | None:
    if expected == "nonzero":
        if returncode == 0:
            return f"{label}: expected non-zero exit, got 0"
        if returncode < 0 or returncode >= 128:
            return f"{label}: crashed with exit {returncode}"
        return None
    if returncode != expected:
        return f"{label}: expected exit {expected}, got {returncode}"
    return None


def decode_output(raw: bytes, label: str) -> tuple[str | None, str | None]:
    try:
        return raw.decode("utf-8"), None
    except UnicodeDecodeError as exc:
        return None, f"{label}: output is not valid UTF-8 ({exc})"


def run_process(binary: Path, args: list[str], timeout: int) -> tuple[subprocess.CompletedProcess | None, str | None]:
    try:
        proc = subprocess.run(
            [str(binary), *args],
            capture_output=True,
            timeout=timeout,
            cwd=str(binary.resolve().parent.parent),
        )
    except subprocess.TimeoutExpired:
        return None, f"timed out after {timeout}s"
    return proc, None


def grammar_error_count(raw: bytes) -> int | None:
    clean = ANSI_RE.sub(b"", raw).decode("utf-8", errors="replace")
    matches = re.findall(r"(\d+) errors?", clean)
    return int(matches[-1]) if matches else None


def run_fixture(binary: Path, fixture: Path, root: Path) -> tuple[bool, str]:
    data = fixture.read_bytes()
    spec = parse_directives(data)
    rel = fixture.relative_to(root)
    modes = ["grammar"] if spec["mode"] == "grammar" else ["grammar", "run"]

    if "grammar" in modes:
        proc, err = run_process(binary, ["-grammar", str(fixture.resolve())], spec["timeout"])
        if err:
            return False, f"{rel} [grammar]: {err}"
        assert proc is not None
        failure = check_exit(proc.returncode, spec["grammar_exit"], f"{rel} [grammar]")
        if failure:
            return False, failure
        raw = proc.stdout + proc.stderr
        text, decode_error = decode_output(raw, f"{rel} [grammar]")
        if decode_error:
            return False, decode_error
        assert text is not None
        for needle in spec["grammar_contains"]:
            if needle not in text:
                return False, f"{rel} [grammar]: missing {needle!r}\n{text}"
        for forbidden in spec["grammar_not_contains"]:
            if forbidden in text:
                return False, f"{rel} [grammar]: forbidden text {forbidden!r}\n{text}"
        if spec["grammar_error_count"] is not None:
            count = grammar_error_count(raw)
            if count != spec["grammar_error_count"]:
                return False, (
                    f"{rel} [grammar]: expected {spec['grammar_error_count']} error(s), "
                    f"got {count}\n{text}"
                )

    if "run" in modes:
        proc, err = run_process(binary, [str(fixture.resolve())], spec["timeout"])
        if err:
            return False, f"{rel} [run]: {err}"
        assert proc is not None
        failure = check_exit(proc.returncode, spec["run_exit"], f"{rel} [run]")
        if failure:
            return False, failure
        raw = proc.stdout + proc.stderr
        text, decode_error = decode_output(raw, f"{rel} [run]")
        if decode_error:
            return False, decode_error
        assert text is not None
        for needle in spec["run_contains"]:
            if needle not in text:
                return False, f"{rel} [run]: missing {needle!r}\n{text}"
        for forbidden in spec["run_not_contains"]:
            if forbidden in text:
                return False, f"{rel} [run]: forbidden text {forbidden!r}\n{text}"

    return True, "OK"


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize validator regression suite")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    parser.add_argument("--fixtures", default=None, help="Fixture directory override")
    args = parser.parse_args()

    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    root = Path(__file__).resolve().parent
    fixtures_dir = Path(args.fixtures) if args.fixtures else root / "fixtures"

    fixtures: list[Path] = []
    for group in ("valid", "invalid"):
        group_dir = fixtures_dir / group
        if group_dir.exists():
            fixtures.extend(
                path for path in sorted(group_dir.rglob("*.nva"))
                if "modules" not in path.relative_to(fixtures_dir).parts
            )

    total = 0
    passed = 0
    failures: list[tuple[Path, str]] = []
    print(f"=== Running validator suite ({len(fixtures)} fixtures) with {binary} ===")
    for fixture in fixtures:
        total += 1
        ok, message = run_fixture(binary, fixture, fixtures_dir)
        rel = fixture.relative_to(fixtures_dir)
        if ok:
            passed += 1
            print(f"[PASS] {rel}")
        else:
            failures.append((rel, message))
            print(f"[FAIL] {rel}")
            print(f"       {message.replace(chr(10), chr(10) + '       ')}")

    print("=" * 80)
    print(f"Summary: {passed}/{total} validator fixtures passed")
    if failures:
        for rel, _ in failures:
            print(f"  - {rel}")
        return 1
    print(f"[PASS] validator suite: {passed}/{total} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
