#!/usr/bin/env python3
"""Run randomized out-of-catalog requests across all applicable benchmark targets."""

from __future__ import annotations

import argparse
import json
import random
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CATALOG_PATH = ROOT / "benchmarks" / "catalog" / "categories.json"
sys.path.insert(0, str(ROOT / "benchmarks" / "runners"))
import run_matrix  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--seed", type=int, default=20261223)
    parser.add_argument("--cases-per-op", type=int, default=2)
    parser.add_argument("--build", action="store_true")
    args = parser.parse_args()
    catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    operations = catalog["operations"]
    targets = catalog["targets"]
    by_op: dict[str, list[dict]] = {}
    for category in catalog["categories"]:
        if not category["external"]:
            by_op.setdefault(category["op"], []).append(category)
    rng = random.Random(args.seed)
    cases: list[tuple[str, int, int, list[str]]] = []
    for op, categories in sorted(by_op.items()):
        op_targets = operations.get(op, {}).get("targets", targets)
        sizes = [category["n"] for category in categories]
        min_n = min(sizes)
        max_n = min(max(sizes), max(min_n, min_n * 4))
        for _ in range(args.cases_per_op):
            n = rng.randint(min_n, max(min_n, max_n))
            seed = rng.randint(1000, 999999)
            op_name = op
            line = f"{op_name} {n} {seed}"
            cases.append((op_name, n, seed, [target for target in op_targets]))
    commands = run_matrix.build_commands()
    if args.build:
        run_matrix.build_targets()
    for target in targets:
        if not any(target in case[3] for case in cases):
            continue
        command = commands[target]
        if not Path(command[0]).exists() and "/" in command[0]:
            print(f"[FAIL] randomized conformance: missing target binary {command[0]}", file=sys.stderr)
            return 1
    requests: dict[str, list[tuple[str, int, int]]] = {target: [] for target in targets}
    expected_checksums: dict[tuple[str, int, int], int] = {}
    for op, n, seed, op_targets in cases:
        for target in op_targets:
            requests[target].append((op, n, seed))
    outputs: dict[str, dict[tuple[str, int, int], int]] = {}
    for target in targets:
        if not requests[target]:
            continue
        lines = [f"{op} {n} {seed}" for op, n, seed in requests[target]]
        parsed, _rss = run_matrix.run_batch(target, commands[target], lines, 0)
        outputs[target] = {key: checksum for key, (checksum, _ns) in parsed.items()}
    failures = []
    for op, n, seed, op_targets in cases:
        key = (op, n, seed)
        values = {}
        for target in op_targets:
            if target not in outputs or key not in outputs[target]:
                failures.append(f"{key}/{target}: missing result")
                continue
            values[target] = outputs[target][key]
        if len(set(values.values())) > 1:
            failures.append(f"{key}: checksum mismatch {values}")
        if not values:
            failures.append(f"{key}: no measured targets")
    if failures:
        for failure in failures[:20]:
            print(f"[FAIL] randomized conformance: {failure}", file=sys.stderr)
        return 1
    print(
        f"[PASS] randomized conformance: {len(cases)} out-of-catalog cases across "
        f"{len(set(case[0] for case in cases))} operations and {len(targets)} targets"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
