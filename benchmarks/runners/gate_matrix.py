#!/usr/bin/env python3
"""Permanent controlled benchmark regression gate against the G002 final baseline."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BENCH_ROOT = HERE.parent
ROOT = BENCH_ROOT.parent
CATALOG_PATH = BENCH_ROOT / "catalog" / "categories.json"


def _metric(result: dict) -> float:
    for key in ("median_ns", "median_ms", "value"):
        value = result.get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value):
            return float(value)
    return float("nan")


def _check_timing(category: dict, target: str, result: dict, rounds: int, label: str,
                  failures: list[str]) -> None:
    status = result.get("status")
    if status == "measured":
        metric = _metric(result)
        if not math.isfinite(metric) or metric <= 0:
            failures.append(f"{label} {category['id']}/{target}: non-positive or non-finite timing")
            return
        if category["external"]:
            samples = result.get("samples")
            if not isinstance(samples, list) or len(samples) != rounds or any(
                not isinstance(v, (int, float)) or not math.isfinite(v) or v <= 0 for v in samples):
                failures.append(f"{label} {category['id']}/{target}: invalid external runtime samples")
                return
            if abs(statistics.median(samples) - float(result.get("median_ms", -1))) > 1e-3:
                failures.append(f"{label} {category['id']}/{target}: median_ms does not match samples")
        else:
            samples = result.get("samples_ns")
            if not isinstance(samples, list) or len(samples) != rounds or any(
                not isinstance(v, int) or v <= 0 for v in samples):
                failures.append(f"{label} {category['id']}/{target}: invalid batch timing samples")
                return
            expected_median = int(round(statistics.median(samples)))
            if expected_median != result.get("median_ns"):
                failures.append(f"{label} {category['id']}/{target}: sample median mismatch")
        checksum = result.get("checksum")
        if not isinstance(checksum, int) or not 0 <= checksum < 1000003:
            failures.append(f"{label} {category['id']}/{target}: invalid checksum")
    elif status == "not_applicable":
        if not isinstance(result.get("reason"), str) or not result["reason"].strip():
            failures.append(f"{label} {category['id']}/{target}: not_applicable without reason")
    else:
        failures.append(f"{label} {category['id']}/{target}: invalid status {status!r}")


def validate_matrix(document: dict, catalog: dict, label: str,
                    require_checksum_parity: bool = True) -> list[str]:
    failures: list[str] = []
    if not isinstance(document, dict):
        return [f"{label}: root must be an object"]
    if document.get("schema_version") != 1 or document.get("goal") != "G001":
        failures.append(f"{label}: invalid schema or goal identity")
    if require_checksum_parity and document.get("checksum_parity") != "verified":
        failures.append(f"{label}: checksum parity is not verified")
    expected_hash = hashlib.sha256(CATALOG_PATH.read_bytes()).hexdigest()
    if document.get("catalog_sha256") != expected_hash:
        failures.append(f"{label}: catalog hash drift")
    targets = document.get("targets")
    if targets != catalog["targets"]:
        failures.append(f"{label}: target list/order drift")
        return failures
    categories = document.get("categories")
    if not isinstance(categories, list) or len(categories) != len(catalog["categories"]):
        failures.append(f"{label}: category count mismatch")
        return failures
    rounds = document.get("rounds")
    if not isinstance(rounds, int) or rounds < 1:
        failures.append(f"{label}: invalid rounds")
        return failures
    catalog_by_id = {category["id"]: category for category in catalog["categories"]}
    seen: set[str] = set()
    measured = 0
    excluded = 0
    for category in categories:
        cid = category.get("id")
        if cid not in catalog_by_id or cid in seen:
            failures.append(f"{label}: duplicate or unknown category {cid!r}")
            continue
        seen.add(cid)
        expected = catalog_by_id[cid]
        for key in ("domain", "op", "n", "seed", "kind", "targets"):
            if category.get(key) != expected.get(key):
                failures.append(f"{label}: {cid} catalog field drift: {key}")
        results = category.get("results")
        if not isinstance(results, dict) or set(results) != set(targets):
            failures.append(f"{label}: {cid} missing or extra target results")
            continue
        checksums = set()
        for target in targets:
            target_result = results[target]
            if not isinstance(target_result, dict):
                failures.append(f"{label}: {cid}/{target} invalid result object")
                continue
            _check_timing(category, target, target_result, rounds, label, failures)
            if target_result.get("status") == "measured":
                measured += 1
                checksums.add(target_result.get("checksum"))
            elif target_result.get("status") == "not_applicable":
                excluded += 1
            if target in expected["targets"] and target_result.get("status") != "measured":
                failures.append(f"{label}: {cid}/{target} applicable target lost")
        if len(checksums) > 1:
            failures.append(f"{label}: {cid} checksum parity drift across targets {sorted(checksums)}")
        if not any(results[t].get("status") == "measured" for t in targets):
            failures.append(f"{label}: {cid} has no measured target")
    summary = document.get("summary")
    if not isinstance(summary, dict):
        failures.append(f"{label}: missing summary")
    else:
        if summary.get("categories") != len(catalog["categories"]):
            failures.append(f"{label}: summary category count mismatch")
        if summary.get("applicable_pairs") != measured or summary.get("not_applicable_pairs") != excluded:
            failures.append(f"{label}: summary pair counts mismatch")
        if not isinstance(summary.get("ram"), dict):
            failures.append(f"{label}: missing RAM summary")
    return failures


def validate_gate(current: dict, baseline: dict, catalog: dict, *,
                  min_rounds: int = 1,
                  rss_regression_percent: float = 0.0,
                  startup_regression_percent: float = 0.0) -> tuple[list[str], dict]:
    failures: list[str] = []
    failures.extend(validate_matrix(current, catalog, "current"))
    failures.extend(validate_matrix(baseline, catalog, "baseline"))
    rounds = current.get("rounds", 0)
    if isinstance(rounds, int) and rounds < min_rounds:
        failures.append(f"current rounds {rounds} below required {min_rounds}")
    if baseline.get("rounds", 0) < 101:
        failures.append(f"baseline rounds {baseline.get('rounds')} below G002 final contract 101")
    if failures:
        return failures, {}
    baseline_categories = {c["id"]: c for c in baseline["categories"]}
    current_categories = {c["id"]: c for c in current["categories"]}
    targets = catalog["targets"]
    wins = 0
    min_margin = 1.0
    for cid, base_cat in baseline_categories.items():
        cur_cat = current_categories.get(cid)
        if cur_cat is None:
            failures.append(f"lost category {cid}")
            continue
        for target in targets:
            base_result = base_cat["results"][target]
            cur_result = cur_cat["results"][target]
            if base_result.get("status") == "measured":
                if cur_result.get("status") != "measured":
                    failures.append(f"lost measured pair {cid}/{target}")
                    continue
                if cur_result.get("checksum") != base_result.get("checksum"):
                    failures.append(
                        f"checksum drift {cid}/{target}: {cur_result.get('checksum')} != {base_result.get('checksum')}"
                    )
        measured = []
        for target in targets:
            result = cur_cat["results"][target]
            if result.get("status") == "measured":
                measured.append((_metric(result), target))
        if not measured:
            failures.append(f"{cid}: no measured results")
            continue
        measured.sort()
        if measured[0][1] != "nevaarize":
            failures.append(f"{cid}: nevaarize is not first (best={measured[0][1]}:{measured[0][0]})")
            continue
        nevaarize_metric = measured[0][0]
        if len(measured) > 1:
            competitor_metric = measured[1][0]
            if competitor_metric <= nevaarize_metric:
                failures.append(f"{cid}: nevaarize lacks strict first-place margin")
                continue
            if competitor_metric > 0:
                min_margin = min(min_margin, (competitor_metric - nevaarize_metric) / competitor_metric)
        wins += 1

    baseline_ram = baseline.get("summary", {}).get("ram", {}).get("nevaarize", {})
    current_ram = current.get("summary", {}).get("ram", {}).get("nevaarize", {})
    baseline_batch = baseline_ram.get("batch_peak_rss_kb_median", 0)
    baseline_startup_rss = baseline_ram.get("startup_peak_rss_kb", 0)
    current_batch = current_ram.get("batch_peak_rss_kb_median", 0)
    current_startup_rss = current_ram.get("startup_peak_rss_kb", 0)
    if baseline_batch <= 0 or baseline_startup_rss <= 0:
        failures.append("baseline RAM summary missing nevaarize measurements")
    else:
        if current_batch > baseline_batch * (1.0 + rss_regression_percent / 100.0):
            failures.append(
                f"batch RSS regression: {current_batch} KB > baseline {baseline_batch} KB"
            )
        if current_startup_rss > baseline_startup_rss * (1.0 + rss_regression_percent / 100.0):
            failures.append(
                f"startup RSS regression: {current_startup_rss} KB > baseline {baseline_startup_rss} KB"
            )
    for category in current["categories"]:
        if not str(category["id"]).startswith("runtime.startup."):
            continue
        base_cat = baseline_categories.get(category["id"], {})
        base_result = base_cat.get("results", {}).get("nevaarize", {})
        cur_result = category["results"].get("nevaarize", {})
        if base_result.get("status") != "measured" or cur_result.get("status") != "measured":
            failures.append(f"{category['id']}: startup measurement missing")
            continue
        base_value = float(base_result.get("value", 0.0))
        cur_value = float(cur_result.get("value", 0.0))
        if base_value <= 0 or cur_value <= 0:
            failures.append(f"{category['id']}: invalid startup latency")
        elif cur_value > base_value * (1.0 + startup_regression_percent / 100.0):
            failures.append(
                f"{category['id']}: startup latency regression {cur_value:.4f} > {base_value:.4f} ms"
            )
    if wins != len(catalog["categories"]):
        failures.append(f"win count {wins} != {len(catalog['categories'])}")
    report = {
        "categories": len(catalog["categories"]),
        "wins": wins,
        "rounds": rounds,
        "min_margin": min_margin,
        "rss_batch_kb": current_batch,
        "rss_startup_kb": current_startup_rss,
        "baseline_rss_batch_kb": baseline_batch,
        "baseline_rss_startup_kb": baseline_startup_rss,
        "checksum_parity": "verified",
    }
    return failures, report


def main() -> int:
    parser = argparse.ArgumentParser(description="Gate benchmark matrix against G002 final baseline")
    parser.add_argument("--current", default=str(BENCH_ROOT / "results" / "latest" / "results.json"))
    parser.add_argument("--baseline", default=str(BENCH_ROOT / "results" / "g002-final" / "results.json"))
    parser.add_argument("--min-rounds", type=int, default=101)
    parser.add_argument("--rss-regression-percent", type=float, default=0.0)
    parser.add_argument("--startup-regression-percent", type=float, default=0.0)
    parser.add_argument("--report")
    args = parser.parse_args()
    try:
        current = json.loads(Path(args.current).read_text(encoding="utf-8"))
        baseline = json.loads(Path(args.baseline).read_text(encoding="utf-8"))
        catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"[FAIL] benchmark gate: {exc}", file=sys.stderr)
        return 1
    failures, report = validate_gate(
        current, baseline, catalog, min_rounds=args.min_rounds,
        rss_regression_percent=args.rss_regression_percent,
        startup_regression_percent=args.startup_regression_percent,
    )
    if args.report and report:
        Path(args.report).write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    if failures:
        for failure in failures[:50]:
            print(f"[FAIL] benchmark gate: {failure}", file=sys.stderr)
        if len(failures) > 50:
            print(f"[FAIL] benchmark gate: {len(failures) - 50} more failures", file=sys.stderr)
        return 1
    print(
        f"[PASS] benchmark gate: {report['categories']}/{report['categories']} categories won by "
        f"nevaarize across {report['rounds']} rounds, checksum parity verified, "
        f"min margin {report['min_margin']:.6f}, batch RSS {report['rss_batch_kb']} KB, "
        f"startup RSS {report['rss_startup_kb']} KB"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
