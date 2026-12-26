#!/usr/bin/env python3
"""Self-tests for the G001 benchmark catalog audit and runner parsing."""

from __future__ import annotations

import copy
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CATALOG_DIR = ROOT / "benchmarks" / "catalog"
RUNNER_DIR = ROOT / "benchmarks" / "runners"
sys.path.insert(0, str(CATALOG_DIR))
sys.path.insert(0, str(RUNNER_DIR))

import audit_catalog  # noqa: E402
import gate_matrix  # noqa: E402
import run_matrix  # noqa: E402


def main() -> int:
    failures: list[str] = []
    checks = 0

    catalog_path = CATALOG_DIR / "categories.json"
    document = json.loads(catalog_path.read_text(encoding="utf-8"))
    errors = audit_catalog.audit_document(document)
    checks += 1
    if errors:
        failures.append(f"repository catalog audit failed: {errors[:5]}")

    checks += 1
    if len(document["categories"]) < 300:
        failures.append(f"catalog has only {len(document['categories'])} categories")
    checks += 1
    if document["targets"] != audit_catalog.EXPECTED_TARGETS:
        failures.append("catalog target list does not match G001 target list")
    checks += 1
    domains = {category["domain"] for category in document["categories"]}
    if domains != set(audit_catalog.EXPECTED_DOMAINS):
        failures.append("catalog domain coverage mismatch")

    checks += 1
    stale_errors = audit_catalog.validate_generated_parity(document)
    if stale_errors:
        failures.append(f"catalog parity check failed: {stale_errors}")

    bad_reason = copy.deepcopy(document)
    for category in bad_reason["categories"]:
        if category["excluded"]:
            key = next(iter(category["excluded"]))
            category["excluded"][key] = ""
            break
    checks += 1
    if not any("requires a non-empty reason" in error for error in audit_catalog.audit_document(bad_reason)):
        failures.append("catalog audit failed to reject empty not_applicable reason")

    duplicate = copy.deepcopy(document)
    duplicate["categories"].append(copy.deepcopy(duplicate["categories"][0]))
    checks += 1
    if not any("duplicate id" in error for error in audit_catalog.audit_document(duplicate)):
        failures.append("catalog audit failed to reject duplicate category id")

    uncovered = copy.deepcopy(document)
    for category in uncovered["categories"]:
        if category["excluded"]:
            excluded_target = next(iter(category["excluded"]))
            del category["excluded"][excluded_target]
            break
    checks += 1
    if not any("does not cover" in error for error in audit_catalog.audit_document(uncovered)):
        failures.append("catalog audit failed to reject incomplete applicability coverage")

    valid_proc = subprocess.CompletedProcess(
        args=["bench"], returncode=0,
        stdout="int_mix 10 1 42 1000\n", stderr="",
    )
    parsed = run_matrix.parse_batch_output(valid_proc, ["int_mix 10 1"], "valid")
    checks += 1
    if parsed != {("int_mix", 10, 1): (42, 1000)}:
        failures.append(f"runner output parser returned wrong result: {parsed}")

    bad_checksum_proc = subprocess.CompletedProcess(
        args=["bench"], returncode=0,
        stdout="int_mix 10 1 1000003 1000\n", stderr="",
    )
    checks += 1
    try:
        run_matrix.parse_batch_output(bad_checksum_proc, ["int_mix 10 1"], "bad-checksum")
    except RuntimeError:
        pass
    else:
        failures.append("runner output parser accepted out-of-range checksum")

    missing_proc = subprocess.CompletedProcess(args=["bench"], returncode=0, stdout="", stderr="")
    checks += 1
    try:
        run_matrix.parse_batch_output(missing_proc, ["int_mix 10 1"], "missing")
    except RuntimeError:
        pass
    else:
        failures.append("runner output parser accepted missing result")

    nonzero_proc = subprocess.CompletedProcess(args=["bench"], returncode=1, stdout="", stderr="")
    checks += 1
    try:
        run_matrix.parse_batch_output(nonzero_proc, ["int_mix 10 1"], "failed")
    except RuntimeError:
        pass
    else:
        failures.append("runner output parser accepted non-zero exit")

    malformed_proc = subprocess.CompletedProcess(
        args=["bench"], returncode=0, stdout="int_mix 10 1 42\n", stderr=""
    )
    checks += 1
    try:
        run_matrix.parse_batch_output(malformed_proc, ["int_mix 10 1"], "malformed")
    except RuntimeError:
        pass
    else:
        failures.append("runner output parser accepted malformed output line")

    duplicate_proc = subprocess.CompletedProcess(
        args=["bench"], returncode=0,
        stdout="int_mix 10 1 42 1000\nint_mix 10 1 42 1100\n", stderr="",
    )
    checks += 1
    try:
        run_matrix.parse_batch_output(duplicate_proc, ["int_mix 10 1"], "duplicate")
    except RuntimeError:
        pass
    else:
        failures.append("runner output parser accepted duplicate result line")

    checks += 1
    try:
        run_matrix.validate_timing_consistency(2_000_000_000, 1_000_000_000, "impossible")
    except RuntimeError:
        pass
    else:
        failures.append("runner timing validator accepted impossible timing")

    checks += 1
    try:
        run_matrix.validate_timing_consistency(500_000, 1_000_000, "valid")
    except RuntimeError as exc:
        failures.append(f"runner timing validator rejected valid timing: {exc}")

    baseline = json.loads((ROOT / "benchmarks" / "results" / "g002-final" / "results.json").read_text(encoding="utf-8"))
    catalog = document
    gate_failures, gate_report = gate_matrix.validate_gate(
        baseline, baseline, catalog, min_rounds=101)
    checks += 1
    if gate_failures or gate_report.get("wins") != 321 or gate_report.get("rounds") != 101:
        failures.append(f"benchmark gate rejected G002 final baseline: {gate_failures[:3]}")
    checks += 1
    if gate_matrix.validate_matrix(baseline, catalog, "baseline") != []:
        failures.append("benchmark gate matrix validation rejected G002 final baseline")

    lost = copy.deepcopy(baseline)
    for category in lost["categories"]:
        for target in catalog["targets"]:
            result = category["results"][target]
            if result.get("status") == "measured" and target != "nevaarize":
                category["results"][target] = {"status": "not_applicable", "reason": "synthetic lost pair"}
                break
        if any(category["results"][t].get("status") == "not_applicable" and
               category["results"][t].get("reason") == "synthetic lost pair" for t in catalog["targets"]):
            break
    checks += 1
    lost_failures, _ = gate_matrix.validate_gate(lost, baseline, catalog, min_rounds=101)
    if not any("lost" in item for item in lost_failures):
        failures.append("benchmark gate accepted a lost measured pair")

    drift = copy.deepcopy(baseline)
    for category in drift["categories"]:
        for target in catalog["targets"]:
            result = category["results"][target]
            if result.get("status") == "measured":
                result["checksum"] = (result.get("checksum", 0) + 1) % 1000003
                break
        if drift["categories"][0]["results"] != baseline["categories"][0]["results"]:
            break
    checks += 1
    drift_failures, _ = gate_matrix.validate_gate(drift, baseline, catalog, min_rounds=101)
    if not any("checksum drift" in item or "checksum parity drift" in item for item in drift_failures):
        failures.append("benchmark gate accepted checksum drift")

    tightened = copy.deepcopy(baseline)
    first = tightened["categories"][0]
    first["results"]["nevaarize"], first["results"]["c"] = (
        first["results"]["c"], first["results"]["nevaarize"])
    checks += 1
    tighten_failures, _ = gate_matrix.validate_gate(tightened, baseline, catalog, min_rounds=101)
    if not any("nevaarize is not first" in item for item in tighten_failures):
        failures.append("benchmark gate accepted a category where nevaarize is not first")

    bad_timing = copy.deepcopy(baseline)
    for category in bad_timing["categories"]:
        result = category["results"].get("nevaarize", {})
        if result.get("status") == "measured" and isinstance(result.get("samples_ns"), list):
            result["samples_ns"][0] = 0
            break
    checks += 1
    timing_failures = gate_matrix.validate_matrix(bad_timing, catalog, "bad-timing")
    if not any("invalid batch timing samples" in item for item in timing_failures):
        failures.append("benchmark gate accepted suspicious zero timing sample")

    memory = copy.deepcopy(baseline)
    memory["summary"]["ram"]["nevaarize"]["batch_peak_rss_kb_median"] += 1
    checks += 1
    memory_failures, _ = gate_matrix.validate_gate(memory, baseline, catalog, min_rounds=101)
    if not any("batch RSS regression" in item for item in memory_failures):
        failures.append("benchmark gate accepted batch RSS regression")

    startup = copy.deepcopy(baseline)
    for category in startup["categories"]:
        if category["id"].startswith("runtime.startup."):
            category["results"]["nevaarize"], category["results"]["php"] = (
                category["results"]["php"], category["results"]["nevaarize"])
            break
    checks += 1
    startup_failures, _ = gate_matrix.validate_gate(startup, baseline, catalog, min_rounds=101)
    if not any("startup latency regression" in item for item in startup_failures):
        failures.append("benchmark gate accepted startup latency regression")

    round_short = copy.deepcopy(baseline)
    round_short["rounds"] = 3
    checks += 1
    short_failures, _ = gate_matrix.validate_gate(round_short, baseline, catalog, min_rounds=101)
    if not any("below required 101" in item for item in short_failures):
        failures.append("benchmark gate accepted a 3-round matrix for 101-round requirement")

    forbidden = [
        "bench_matrix", "benchmarks/", "G001", "g001", "categories.json",
        "int_mix", "int_divmod", "float_ops", "array_matmul", "array_stencil",
        "string_append", "string_hash", "string_split_join", "map_int",
        "map_string", "queue_ops", "control_fib", "control_call", "alloc_churn",
        "algo_sieve", "algo_knapsack", "algo_lcs", "crypto_lcg", "io_file",
        "thread_parallel", "json_ops",
    ]
    checks += 1
    leaks = []
    for base in (ROOT / "core" / "src" / "jit", ROOT / "core" / "include"):
        for path in sorted(base.rglob("*")):
            if path.suffix not in (".cpp", ".hpp", ".h"):
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            for token in forbidden:
                if token in text:
                    leaks.append(f"{path.relative_to(ROOT)}:{token}")
                    break
    if leaks:
        failures.append(f"core JIT contains benchmark identity guards/tokens: {leaks[:5]}")

    if failures:
        for failure in failures:
            print(f"[FAIL] benchmark self-test: {failure}", file=sys.stderr)
        return 1
    print(f"[PASS] benchmark self-test: {checks}/{checks} catalog, applicability, and parser checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
