#!/usr/bin/env python3
"""Audit the G001 benchmark catalog for schema, coverage, and applicability."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CATALOG_PATH = HERE / "categories.json"
EXPECTED_TARGETS = [
    "nevaarize", "c", "cpp", "rust", "zig", "go", "luajit", "php", "node",
]
EXPECTED_DOMAINS = [
    "numeric", "arrays", "strings", "collections", "memory", "functions",
    "compiler_runtime", "concurrency", "io_storage", "network",
    "systems_security", "backend", "graphics", "ml", "algorithms", "reliability",
]
REQUIRED_CATEGORY_KEYS = {
    "id", "domain", "title", "kind", "external", "op", "n", "seed", "ops",
    "unit", "targets", "excluded", "checksum",
}
ID_RE = re.compile(r"^[a-z][a-z0-9_]*\.[a-z][a-z0-9_]*\.p\d{2,3}$")


def audit_document(document: dict) -> list[str]:
    errors: list[str] = []
    if document.get("schema_version") != 1:
        errors.append("schema_version must be 1")
    if document.get("modulus") != 1000003:
        errors.append("modulus must be 1000003")
    targets = document.get("targets")
    if targets != EXPECTED_TARGETS:
        errors.append(f"targets must equal {EXPECTED_TARGETS}, got {targets!r}")
    domains = document.get("domains")
    if domains != EXPECTED_DOMAINS:
        errors.append(f"domains must equal the 16 G001 domains, got {domains!r}")
    operations = document.get("operations")
    if not isinstance(operations, dict) or not operations:
        errors.append("operations must be a non-empty object")
        operations = {}
    categories = document.get("categories")
    if not isinstance(categories, list):
        return errors + ["categories must be an array"]
    if len(categories) < 300:
        errors.append(f"catalog has {len(categories)} categories, need at least 300")
    seen_ids: set[str] = set()
    covered_domains: set[str] = set()
    target_set = set(EXPECTED_TARGETS)
    for index, category in enumerate(categories):
        label = f"category[{index}]"
        if not isinstance(category, dict):
            errors.append(f"{label}: must be an object")
            continue
        missing = REQUIRED_CATEGORY_KEYS - set(category)
        if missing:
            errors.append(f"{label}: missing keys {sorted(missing)}")
            continue
        cid = category["id"]
        if not isinstance(cid, str) or not ID_RE.match(cid):
            errors.append(f"{label}: invalid id {cid!r}")
        elif cid in seen_ids:
            errors.append(f"{label}: duplicate id {cid}")
        else:
            seen_ids.add(cid)
        domain = category["domain"]
        if domain not in EXPECTED_DOMAINS:
            errors.append(f"{label}: unknown domain {domain!r}")
        else:
            covered_domains.add(domain)
        if not isinstance(category["title"], str) or not category["title"].strip():
            errors.append(f"{label}: title must be non-empty")
        if category["kind"] not in ("runtime", "workload"):
            errors.append(f"{label}: invalid kind {category['kind']!r}")
        if not isinstance(category["external"], bool):
            errors.append(f"{label}: external must be boolean")
        op = category["op"]
        if op not in operations:
            errors.append(f"{label}: unknown operation {op!r}")
        elif category["external"]:
            if domain != "compiler_runtime" or not isinstance(cid, str) or not cid.startswith("runtime.startup."):
                errors.append(f"{label}: external runtime probe id must use runtime.startup in compiler_runtime")
        elif not isinstance(cid, str) or not cid.startswith(f"{domain}.{op}."):
            errors.append(f"{label}: id {cid} does not match domain and operation {op}")
        if not category["external"] and isinstance(cid, str) and not cid.startswith(f"{domain}."):
            errors.append(f"{label}: id {cid} does not start with domain {domain}")
        for field in ("n", "seed", "ops"):
            value = category[field]
            if not isinstance(value, int) or isinstance(value, bool):
                errors.append(f"{label}: {field} must be an integer")
            elif field == "seed" and value < 1:
                errors.append(f"{label}: seed must be positive")
            elif field != "seed" and value < 0:
                errors.append(f"{label}: {field} must be non-negative")
        if category["external"]:
            if op != "noop":
                errors.append(f"{label}: external runtime probe must use op noop")
            if category["n"] != 0 or category["ops"] != 1:
                errors.append(f"{label}: external runtime probe requires n=0 and ops=1")
            if category["unit"] != "ms":
                errors.append(f"{label}: external runtime probe requires unit ms")
        else:
            if category["n"] <= 0 or category["ops"] <= 0:
                errors.append(f"{label}: workload requires positive n and ops")
            if category["unit"] != "ops/sec":
                errors.append(f"{label}: workload requires unit ops/sec")
        checksum = category["checksum"]
        if not isinstance(checksum, str) or not checksum.strip():
            errors.append(f"{label}: checksum rule must be non-empty")
        applied = category["targets"]
        excluded = category["excluded"]
        if not isinstance(applied, list) or not isinstance(excluded, dict):
            errors.append(f"{label}: targets must be a list and excluded an object")
            continue
        if any(not isinstance(target, str) or target not in target_set for target in applied):
            errors.append(f"{label}: targets contains unknown target")
        if len(set(applied)) != len(applied):
            errors.append(f"{label}: targets contains duplicates")
        unknown_excluded = sorted(set(excluded) - target_set)
        if unknown_excluded:
            errors.append(f"{label}: excluded contains unknown targets {unknown_excluded}")
        overlap = sorted(set(applied) & set(excluded))
        if overlap:
            errors.append(f"{label}: targets and excluded overlap on {overlap}")
        if set(applied) | set(excluded) != target_set:
            missing_targets = sorted(target_set - (set(applied) | set(excluded)))
            errors.append(f"{label}: applicability does not cover {missing_targets}")
        for target, reason in excluded.items():
            if not isinstance(reason, str) or not reason.strip():
                errors.append(f"{label}: excluded target {target} requires a non-empty reason")
    missing_domains = [domain for domain in EXPECTED_DOMAINS if domain not in covered_domains]
    if missing_domains:
        errors.append(f"domains without categories: {missing_domains}")
    return errors


def load_catalog(path: Path = CATALOG_PATH) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def validate_generated_parity(document: dict) -> list[str]:
    try:
        sys.path.insert(0, str(HERE))
        import generate_catalog  # type: ignore
    except Exception as exc:
        return [f"cannot import generate_catalog.py: {exc}"]
    generated = generate_catalog.build_document()
    if generated != document:
        return ["categories.json is stale; rerun benchmarks/catalog/generate_catalog.py"]
    return []


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit the G001 benchmark catalog")
    parser.add_argument("--catalog", default=str(CATALOG_PATH))
    parser.add_argument("--skip-parity", action="store_true")
    args = parser.parse_args()
    path = Path(args.catalog).resolve()
    try:
        document = load_catalog(path)
    except (OSError, json.JSONDecodeError) as exc:
        print(f"[FAIL] benchmark catalog audit: cannot read {path}: {exc}", file=sys.stderr)
        return 1
    errors = audit_document(document)
    if not args.skip_parity:
        errors.extend(validate_generated_parity(document))
    if errors:
        for error in errors:
            print(f"[FAIL] benchmark catalog audit: {error}", file=sys.stderr)
        return 1
    categories = document["categories"]
    runtime = sum(1 for c in categories if c["external"])
    print(
        f"[PASS] benchmark catalog audit: {len(categories)} categories across "
        f"{len(document['domains'])} domains, {runtime} external runtime probes, "
        f"{len(document['targets'])} targets"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
