#!/usr/bin/env python3
"""Verify production stdlib expansion across sync, crypto, JSON, time, and durable IO."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
STDLIB_TESTS = Path(__file__).resolve().parent
MODES = (([], "jit"), (["--jit-no-opt"], "no-opt"), (["--eval-oracle"], "eval"))

passed = 0
total = 0


def check(condition: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if condition:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def run_parity(binary: Path, name: str, script: Path, marker: str,
               env_extra: dict[str, str] | None = None,
               modes: tuple[tuple[list[str], str], ...] = MODES) -> None:
    outputs: list[str] = []
    failures: list[str] = []
    for flags, mode_name in modes:
        env = dict(os.environ)
        env.pop("NEVAARIZE_CAPABILITY_MASK", None)
        if env_extra:
            env.update(env_extra)
        try:
            proc = subprocess.run(
                [str(binary), *flags, str(script)],
                cwd=ROOT,
                env=env,
                capture_output=True,
                text=True,
                timeout=30,
            )
        except subprocess.TimeoutExpired:
            failures.append(f"{mode_name}: timeout")
            continue
        combined = proc.stdout + proc.stderr
        if proc.returncode != 0 or marker not in proc.stdout or "[FAIL]" in combined:
            failures.append(
                f"{mode_name}: rc={proc.returncode} stdout={proc.stdout[-240:]!r} stderr={proc.stderr[-240:]!r}"
            )
        outputs.append(proc.stdout)
    parity_ok = len(outputs) == len(modes) and len(set(outputs)) == 1
    if not parity_ok and not failures:
        failures.append("stdout diverged across execution modes")
    check(not failures, name, "; ".join(failures[:3]))


def grammar_check(binary: Path) -> None:
    fixtures = (
        STDLIB_TESTS / "syncPrimitives.nva",
        STDLIB_TESTS / "cryptoAead.nva",
        STDLIB_TESTS / "cryptoStandards.nva",
        STDLIB_TESTS / "jsonPatch.nva",
        STDLIB_TESTS / "jsonProperties.nva",
        STDLIB_TESTS / "timeIso8601.nva",
        STDLIB_TESTS / "atomicWrite.nva",
        STDLIB_TESTS / "atomicWriteDenied.nva",
    )
    failures: list[str] = []
    for fixture in fixtures:
        proc = subprocess.run(
            [str(binary), "-grammar", str(fixture)],
            cwd=ROOT,
            capture_output=True,
            text=True,
            timeout=30,
        )
        combined = proc.stdout + proc.stderr
        if proc.returncode != 0 or "0 errors" not in proc.stdout or "error [" in combined:
            failures.append(f"{fixture.name}: rc={proc.returncode} {combined[-200:]!r}")
    check(
        not failures,
        "grammar validator accepts expanded stdlib fixtures",
        "; ".join(failures[:2]),
    )


def documentation_check() -> None:
    sync_doc = (ROOT / "docs" / "stdlib" / "sync.md").read_text(encoding="utf-8")
    crypto_doc = (ROOT / "docs" / "stdlib" / "crypto.md").read_text(encoding="utf-8")
    json_doc = (ROOT / "docs" / "stdlib" / "json.md").read_text(encoding="utf-8")
    io_doc = (ROOT / "docs" / "stdlib" / "io.md").read_text(encoding="utf-8")
    time_doc = (ROOT / "docs" / "stdlib" / "time.md").read_text(encoding="utf-8")
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    docs_ok = (
        "rwlockCreate" in sync_doc
        and "waitGroupCreate" in sync_doc
        and "ChaCha20Poly1305Encrypt" in crypto_doc
        and "ChaCha20Poly1305Decrypt" in crypto_doc
        and "SHA512Hex" in crypto_doc
        and "HKDFSHA256" in crypto_doc
        and "Base64UrlEncode" in crypto_doc
        and "PointerGet" in json_doc
        and "MergePatch" in json_doc
        and "parseIso8601" in time_doc
        and "formatIso8601" in time_doc
        and "WriteFileAtomic" in io_doc
        and "WriteFileAtomic" in readme
        and "PointerGet" in readme
        and "MergePatch" in readme
    )
    check(
        docs_ok,
        "canonical stdlib docs and README document new methods",
        "missing expansion method marker",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run production stdlib expansion tests.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    atomic_path = Path("/tmp/nva_stdlib_atomic_file.txt")
    for stale in [atomic_path, *Path("/tmp").glob("nva_stdlib_atomic_file.txt.tmp.*")]:
        try:
            stale.unlink()
        except OSError:
            pass

    run_parity(
        binary,
        "sync read-write locks and wait groups work across execution modes",
        STDLIB_TESTS / "syncPrimitives.nva",
        "[PASS] syncPrimitives",
    )
    run_parity(
        binary,
        "ChaCha20-Poly1305 RFC 8439 vector, roundtrip, and tamper rejection",
        STDLIB_TESTS / "cryptoAead.nva",
        "[PASS] cryptoAead",
    )
    run_parity(
        binary,
        "SHA-512, HMAC-SHA-512, PBKDF2-SHA-512, HKDF-SHA-256, and base64url vectors",
        STDLIB_TESTS / "cryptoStandards.nva",
        "[PASS] cryptoStandards",
    )
    run_parity(
        binary,
        "RFC 6901 JSON Pointer vectors, errors, and RFC 7396 Merge Patch vectors",
        STDLIB_TESTS / "jsonPatch.nva",
        "[PASS] jsonPatch",
        {"NEVAARIZE_JSON_MAX_DEPTH": "3"},
    )
    run_parity(
        binary,
        "ISO-8601 UTC parsing, offsets, leap days, formatting, and rejection",
        STDLIB_TESTS / "timeIso8601.nva",
        "[PASS] timeIso8601",
        modes=MODES[:2],
    )
    run_parity(
        binary,
        "atomic durable file write and overwrite semantics",
        STDLIB_TESTS / "atomicWrite.nva",
        "[PASS] atomicWrite",
    )
    temp_leftovers = list(Path("/tmp").glob("nva_stdlib_atomic_file.txt.tmp.*"))
    check(
        not atomic_path.exists() and not temp_leftovers,
        "atomic write cleans up final and temporary files",
        f"path={atomic_path.exists()} temp={temp_leftovers[:3]}",
    )
    run_parity(
        binary,
        "atomic write fails closed when filesystem capabilities are dropped",
        STDLIB_TESTS / "atomicWriteDenied.nva",
        "[PASS] atomicWriteDenied",
        {"NEVAARIZE_CAPABILITY_MASK": "0"},
    )
    grammar_check(binary)
    documentation_check()

    print("=" * 80)
    print(f"Summary: {passed}/{total} stdlib expansion checks passed")
    if passed == total:
        print(f"[PASS] stdlib expansion suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] stdlib expansion suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
