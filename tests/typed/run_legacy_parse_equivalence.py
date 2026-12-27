#!/usr/bin/env python3
"""Snapshot and verify legacy Nevaarize corpus parse/grammar equivalence for G005."""

import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BINARY = ROOT / "bin" / "nevaarize"
DEFAULT_SNAPSHOT = ROOT / "tests" / "typed" / "legacy_parse_baseline.json"
CORPUS_DIRS = [
    "examples",
    "services",
    "languagebench",
    "tests/golden",
    "tests/negative",
]


def collect_files() -> list[Path]:
    files: list[Path] = []
    for rel_dir in CORPUS_DIRS:
        base = ROOT / rel_dir
        if not base.exists():
            continue
        for path in sorted(base.rglob("*.nva")):
            if "typed" in path.parts:
                continue
            files.append(path)
    return files


def run_grammar_batch(binary: Path, files: list[Path]) -> dict[str, dict[str, object]]:
    results: dict[str, dict[str, object]] = {}
    for path in files:
        rel = path.relative_to(ROOT).as_posix()
        proc = subprocess.run(
            [str(binary), "-grammar", str(path)],
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            errors="replace",
            timeout=30,
        )
        # Store deterministic SHA-256 hashes of stdout and stderr plus exit code.
        out_hash = hashlib.sha256(proc.stdout.encode("utf-8")).hexdigest()
        err_hash = hashlib.sha256(proc.stderr.encode("utf-8")).hexdigest()
        results[rel] = {
            "rc": proc.returncode,
            "stdout_sha256": out_hash,
            "stderr_sha256": err_hash,
        }
    return results


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=DEFAULT_BINARY)
    parser.add_argument("--snapshot", type=Path, default=DEFAULT_SNAPSHOT)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--write", action="store_true", help="Write baseline snapshot")
    mode.add_argument("--verify", action="store_true", help="Verify against baseline snapshot")
    args = parser.parse_args()

    if not args.binary.exists():
        print(f"[FAIL] binary not found: {args.binary}", file=sys.stderr)
        return 1

    files = collect_files()
    if not files:
        print("[FAIL] no legacy .nva files found", file=sys.stderr)
        return 1

    current = run_grammar_batch(args.binary, files)

    if args.write:
        args.snapshot.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "schema": 1,
            "binary": args.binary.name,
            "file_count": len(current),
            "files": current,
        }
        args.snapshot.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        print(f"[PASS] wrote legacy parse baseline: {len(current)} files -> {args.snapshot}")
        return 0

    if not args.snapshot.exists():
        print(f"[FAIL] baseline snapshot missing: {args.snapshot}", file=sys.stderr)
        return 1

    baseline = json.loads(args.snapshot.read_text(encoding="utf-8"))
    expected = baseline.get("files", {})
    mismatches: list[str] = []

    for rel, exp in sorted(expected.items()):
        got = current.get(rel)
        if got is None:
            mismatches.append(f"MISSING {rel}")
            continue
        if got != exp:
            mismatches.append(f"DIFF {rel}: expected {exp}, got {got}")

    if mismatches:
        print(f"[FAIL] legacy parse equivalence failed: {len(mismatches)} mismatch(es)", file=sys.stderr)
        for line in mismatches[:20]:
            print(f"  {line}", file=sys.stderr)
        return 1

    print(f"[PASS] legacy parse equivalence verified: {len(expected)}/{len(expected)} files identical")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
