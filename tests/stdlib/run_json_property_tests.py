#!/usr/bin/env python3
"""Deterministic property-based conformance checks for JSON RFC extensions."""

from __future__ import annotations

import argparse
import copy
import json
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DRIVER = Path(__file__).resolve().parent / "jsonProperties.nva"
SEED = 20261218
MODES = (([], "jit"), (["--jit-no-opt"], "no-opt"), (["--eval-oracle"], "eval"))

KEY_POOL = (
    "", "a", "b", "a/b", "m~n", "~1", " ", "k\"q", "i\\j", "nested",
    "items", "flag", "name", "count",
)
STRING_POOL = (
    "", "alpha", "a/b", "m~n", "line\nbreak", "quote\"here", "back\\slash",
    "tab\there", "null", "true", "42", "space value",
)


def canonical_json_text(value: object) -> str:
    return json.dumps(value, separators=(",", ":"), sort_keys=True)


def same_json(actual: object, expected: object) -> bool:
    if type(actual) is not type(expected):
        return False
    if isinstance(actual, dict):
        return actual.keys() == expected.keys() and all(
            same_json(actual[key], expected[key]) for key in actual
        )
    if isinstance(actual, list):
        return len(actual) == len(expected) and all(
            same_json(left, right) for left, right in zip(actual, expected)
        )
    return actual == expected


def random_scalar(rng: random.Random) -> object:
    choice = rng.randrange(5)
    if choice == 0:
        return None
    if choice == 1:
        return rng.choice((True, False))
    if choice == 2:
        return rng.randrange(-1000, 1001)
    return rng.choice(STRING_POOL)


def random_value(rng: random.Random, depth: int) -> object:
    if depth <= 0 or rng.random() < 0.32:
        return random_scalar(rng)
    if rng.random() < 0.55:
        result: dict[str, object] = {}
        for _ in range(rng.randrange(0, 5)):
            result[rng.choice(KEY_POOL)] = random_value(rng, depth - 1)
        return result
    return [random_value(rng, depth - 1) for _ in range(rng.randrange(0, 5))]


def encode_pointer(tokens: list[str]) -> str:
    if not tokens:
        return ""
    encoded = []
    for token in tokens:
        encoded.append(token.replace("~", "~0").replace("/", "~1"))
    return "/" + "/".join(encoded)


def resolve_path(value: object, tokens: list[str]) -> tuple[bool, object]:
    current = value
    for token in tokens:
        if isinstance(current, dict):
            if token not in current:
                return False, None
            current = current[token]
        elif isinstance(current, list):
            if not token.isdigit() or (len(token) > 1 and token[0] == "0"):
                return False, None
            index = int(token)
            if index >= len(current):
                return False, None
            current = current[index]
        else:
            return False, None
    return True, current


def collect_paths(value: object, tokens: list[str], output: list[list[str]], limit: int) -> None:
    if len(output) >= limit:
        return
    output.append(list(tokens))
    if isinstance(value, dict):
        for key in sorted(value):
            collect_paths(value[key], tokens + [key], output, limit)
    elif isinstance(value, list):
        for index, item in enumerate(value):
            collect_paths(item, tokens + [str(index)], output, limit)


def merge_patch_oracle(target: object, patch: object) -> object:
    if not isinstance(patch, dict):
        return copy.deepcopy(patch)
    result = copy.deepcopy(target) if isinstance(target, dict) else {}
    for key, patch_value in patch.items():
        if patch_value is None:
            result.pop(key, None)
        elif isinstance(patch_value, dict):
            result[key] = merge_patch_oracle(result.get(key), patch_value)
        else:
            result[key] = copy.deepcopy(patch_value)
    return result


def make_patch(rng: random.Random, target: object, depth: int) -> object:
    if depth <= 0 or rng.random() < 0.25:
        return random_value(rng, depth)
    if not isinstance(target, dict) or rng.random() < 0.35:
        return random_value(rng, depth)
    patch: dict[str, object] = {}
    keys = list(target.keys())
    rng.shuffle(keys)
    for key in keys[: rng.randrange(0, min(4, len(keys)) + 1)]:
        roll = rng.random()
        if roll < 0.28:
            patch[key] = None
        elif roll < 0.62:
            patch[key] = make_patch(rng, target[key], depth - 1)
        else:
            patch[key] = random_value(rng, depth - 1)
    for _ in range(rng.randrange(0, 3)):
        key = rng.choice(KEY_POOL)
        patch[key] = random_value(rng, depth - 1)
    return patch


def build_cases() -> tuple[list[dict[str, str]], list[tuple[str, object]], list[tuple[object, bool]]]:
    rng = random.Random(SEED)
    cases: list[dict[str, str]] = []
    pointer_expected: list[tuple[str, object]] = []
    merge_expected: list[tuple[object, bool]] = []

    def add_pointer_case(document: object, pointer: str, expected: tuple[str, object]) -> None:
        cases.append({
            "kind": "pointer",
            "doc": canonical_json_text(document),
            "pointer": pointer,
        })
        pointer_expected.append(expected)

    def add_merge_case(target: object, patch: object, check_immutable: bool = True) -> None:
        cases.append({
            "kind": "merge",
            "target": canonical_json_text(target),
            "patch": canonical_json_text(patch),
        })
        merge_expected.append((merge_patch_oracle(target, patch), check_immutable))

    fixed = {
        "foo": ["bar", "baz"],
        "": 0,
        "a/b": 1,
        "m~n": 8,
        "~1": 42,
        "items": [{"name": "x"}, {"name": "y"}],
        "nested": {"flag": True, "count": 3},
    }
    fixed_paths: list[list[str]] = []
    collect_paths(fixed, [], fixed_paths, 64)
    for tokens in fixed_paths:
        add_pointer_case(fixed, encode_pointer(tokens), ("OK", resolve_path(fixed, tokens)[1]))

    for pointer in (
        "foo", "/a~2b", "/trailing~", "/foo/-", "/foo/01", "/foo/00",
        "/foo/2", "/foo/999999999999999999999999", "/missing", "/foo/0/x",
        "/foo/", "/nested/flag/x",
    ):
        add_pointer_case(fixed, pointer, ("ERR", None))

    for _ in range(12):
        document = random_value(rng, 4)
        paths: list[list[str]] = []
        collect_paths(document, [], paths, 32)
        if len(paths) > 8:
            paths = rng.sample(paths, 8)
        for tokens in paths:
            add_pointer_case(document, encode_pointer(tokens), ("OK", resolve_path(document, tokens)[1]))
            if tokens:
                add_pointer_case(document, "/" + encode_pointer(tokens)[1:] + "/__missing__", ("ERR", None))
        add_pointer_case(document, "/__missing__", ("ERR", None))
        add_pointer_case(document, "missing-leading-slash", ("ERR", None))

    fixed_merge_pairs = (
        ({"a": "b"}, {"a": "c"}),
        ({"a": "b"}, {"b": "c"}),
        ({"a": "b"}, {"a": None}),
        ({"a": "b", "b": "c"}, {"a": None}),
        ({"a": ["b"]}, {"a": "c"}),
        ({"a": "c"}, {"a": ["b"]}),
        ({"a": {"b": "c"}}, {"a": {"b": "d", "c": None}}),
        ({"a": [{"b": "c"}]}, {"a": [1]}),
        (["a", "b"], ["c", "d"]),
        ({"a": "b"}, ["c"]),
        ({"a": "foo"}, None),
        ({"a": "foo"}, "bar"),
        ({"e": None}, {"a": 1}),
        ([1, 2], {"a": "b", "c": None}),
        ({}, {"a": {"bb": {"ccc": None}}}),
    )
    for target, patch in fixed_merge_pairs:
        add_merge_case(target, patch)

    for _ in range(60):
        target = random_value(rng, 4)
        patch = make_patch(rng, target, 3)
        add_merge_case(target, patch)

    return cases, pointer_expected, merge_expected


def parse_pointer_line(line: str) -> tuple[str, object]:
    if line == "ERR":
        return "ERR", None
    if not line.startswith("OK\t"):
        raise ValueError(f"unexpected pointer output: {line[:120]!r}")
    return "OK", json.loads(line[3:])


def parse_merge_line(line: str) -> tuple[object, bool]:
    parts = line.split("\t")
    if len(parts) != 3 or parts[0] != "OK" or parts[2] not in {"0", "1"}:
        raise ValueError(f"unexpected merge output: {line[:120]!r}")
    return json.loads(parts[1]), parts[2] == "1"


def run_mode(binary: Path, flags: list[str], cases_path: Path) -> list[str]:
    env = dict(os.environ)
    env.pop("NEVAARIZE_CAPABILITY_MASK", None)
    proc = subprocess.run(
        [str(binary), *flags, str(DRIVER), str(cases_path)],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"rc={proc.returncode} stdout={proc.stdout[-200:]!r} stderr={proc.stderr[-300:]!r}"
        )
    lines = proc.stdout.splitlines()
    if not lines or lines[-1] != "[PASS] jsonProperties":
        raise RuntimeError(f"missing pass marker: stdout={proc.stdout[-300:]!r} stderr={proc.stderr[-300:]!r}")
    if any("[FAIL]" in line for line in lines):
        raise RuntimeError(f"driver reported failure: {proc.stdout[-300:]!r}")
    return lines[:-1]


def main() -> int:
    parser = argparse.ArgumentParser(description="Run deterministic JSON property tests.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    cases, pointer_expected, merge_expected = build_cases()
    pointer_indices = [index for index, case in enumerate(cases) if case["kind"] == "pointer"]
    merge_indices = [index for index, case in enumerate(cases) if case["kind"] == "merge"]

    mode_results: dict[str, list[str]] = {}
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="nevaarize-json-props-") as temp_dir:
        cases_path = Path(temp_dir) / "cases.json"
        cases_path.write_text(json.dumps(cases, separators=(",", ":")), encoding="utf-8")
        for flags, mode_name in MODES:
            try:
                lines = run_mode(binary, flags, cases_path)
            except Exception as exc:
                failures.append(f"{mode_name}: {exc}")
                continue
            if len(lines) != len(cases):
                failures.append(f"{mode_name}: result count {len(lines)} != {len(cases)}")
                continue
            mode_results[mode_name] = lines

    pointer_failures: list[str] = []
    merge_failures: list[str] = []
    pointer_cursor = 0
    merge_cursor = 0
    expected_pointer = {index: value for index, value in zip(pointer_indices, pointer_expected)}
    expected_merge = {index: value for index, value in zip(merge_indices, merge_expected)}

    for flags, mode_name in MODES:
        lines = mode_results.get(mode_name)
        if lines is None:
            continue
        for index, line in enumerate(lines):
            if index in expected_pointer:
                expected_status, expected_value = expected_pointer[index]
                try:
                    status, value = parse_pointer_line(line)
                except Exception as exc:
                    pointer_failures.append(f"{mode_name}[{index}]: {exc}")
                    continue
                pointer_cursor += 1
                if status != expected_status or not same_json(value, expected_value):
                    pointer_failures.append(
                        f"{mode_name}[{index}]: expected {expected_status} {expected_value!r}, "
                        f"got {status} {value!r}"
                    )
            else:
                expected_value, check_immutable = expected_merge[index]
                try:
                    value, unchanged = parse_merge_line(line)
                except Exception as exc:
                    merge_failures.append(f"{mode_name}[{index}]: {exc}")
                    continue
                merge_cursor += 1
                if not same_json(value, expected_value):
                    merge_failures.append(
                        f"{mode_name}[{index}]: expected {expected_value!r}, got {value!r}"
                    )
                if check_immutable and not unchanged:
                    merge_failures.append(f"{mode_name}[{index}]: merge mutated an input")

    checks = [
        (
            "deterministic pointer property cases match RFC 6901 oracle across execution modes",
            not pointer_failures and not failures and pointer_cursor == len(pointer_expected) * len(MODES),
            f"cases={len(pointer_expected)}; " + "; ".join(pointer_failures[:3] or failures[:3]),
        ),
        (
            "deterministic merge property cases match RFC 7396 oracle across execution modes",
            not merge_failures and not failures and merge_cursor == len(merge_expected) * len(MODES),
            f"cases={len(merge_expected)}; " + "; ".join(merge_failures[:3] or failures[:3]),
        ),
    ]
    passed = 0
    for label, ok, detail in checks:
        if ok:
            passed += 1
            print(f"[PASS] {label}")
        else:
            print(f"[FAIL] {label}: {detail}")

    print("=" * 80)
    print(f"Summary: {passed}/{len(checks)} JSON property checks passed")
    if passed == len(checks):
        print(
            f"[PASS] JSON property suite: {len(pointer_expected)} pointer cases, "
            f"{len(merge_expected)} merge cases across {len(MODES)} execution modes"
        )
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
