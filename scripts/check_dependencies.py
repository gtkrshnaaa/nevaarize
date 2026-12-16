#!/usr/bin/env python3
"""CLI entry point for the strict Nevaarize dependency policy guard."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from dependency_policy import audit_source_tree
from dependency_policy.binary_audit import audit_binary


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Enforce the strict C++ stdlib-only dependency policy."
    )
    parser.add_argument(
        "--root",
        default=str(Path(__file__).resolve().parents[1]),
        help="repository root to audit",
    )
    parser.add_argument(
        "--source-only",
        action="store_true",
        help="audit source, manifests, and build flags without checking a binary",
    )
    parser.add_argument(
        "--binary",
        default=None,
        help="path to an executable whose dynamic linkage must be audited",
    )
    parser.add_argument(
        "--binary-only",
        action="store_true",
        help="skip source audit and only audit --binary",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    root = Path(args.root).resolve()
    errors: list[str] = []

    if not args.binary_only:
        errors.extend(audit_source_tree(root))

    checked_binary = None
    if args.binary:
        checked_binary = Path(args.binary).resolve()
        errors.extend(audit_binary(checked_binary))

    if errors:
        for error in errors:
            print(f"[FAIL] dependency policy: {error}", file=sys.stderr)
        return 1

    if not args.binary_only:
        print("[PASS] dependency policy: source, headers, manifests and build flags are strict")
    if checked_binary:
        print(f"[PASS] dependency policy: binary linkage allowlist verified for {checked_binary.name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
