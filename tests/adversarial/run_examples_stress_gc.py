#!/usr/bin/env python3
"""Run the complete example corpus under a selected Nevaarize binary.

Designed for stress-GC verification: every runnable example must exit cleanly,
and scripts with user-visible print/write calls must produce non-empty output.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def needs_output(path: Path) -> bool:
    parts = set(path.parts)
    if parts & {"lib", "models", "utils", "engine"}:
        return False
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return False
    return any(token in text for token in ("print(", "io.Write(", "io.Println("))


def run_one(binary: Path, path: Path, timeout: int, valgrind: bool = False) -> tuple[bool, str]:
    command = [str(binary), str(path)]
    if valgrind:
        command = ["valgrind", "--leak-check=full", "--error-exitcode=1", "--quiet", *command]
    try:
        proc = subprocess.run(
            command,
            cwd=ROOT,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return False, f"timeout after {timeout}s"
    except OSError as exc:
        return False, f"exec error: {exc}"
    combined = (proc.stdout + proc.stderr).strip()
    if proc.returncode != 0:
        return False, f"exit={proc.returncode} stderr={proc.stderr.strip()[:240]!r}"
    if needs_output(path) and not combined:
        return False, "expected non-empty output"
    return True, ""


def main() -> int:
    parser = argparse.ArgumentParser(description="Run all examples under a Nevaarize binary")
    parser.add_argument("--bin", default="./bin/nevaarize-stress-gc")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--exclude", action="append", default=[],
                        help="Example path relative to repository root to skip")
    parser.add_argument("--valgrind", action="store_true")
    args = parser.parse_args()

    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    excluded = {(ROOT / path).resolve() for path in args.exclude}
    files = sorted(path for path in (ROOT / "examples").rglob("*.nva")
                   if path.resolve() not in excluded)
    if args.limit > 0:
        files = files[: args.limit]
    if not files:
        print("[x] No example scripts found", file=sys.stderr)
        return 1
    if excluded:
        print(f"[*] Excluded {len(excluded)} example(s) from this run", flush=True)

    started = time.monotonic()
    failures: list[tuple[Path, str]] = []
    passed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futures = {pool.submit(run_one, binary, f, args.timeout, args.valgrind): f for f in files}
        for index, future in enumerate(concurrent.futures.as_completed(futures), 1):
            path = futures[future]
            ok, detail = future.result()
            if ok:
                passed += 1
            else:
                failures.append((path, detail))
            if index % 100 == 0 or index == len(files):
                print(f"[*] examples progress: {index}/{len(files)} (failures={len(failures)})", flush=True)

    elapsed = time.monotonic() - started
    if failures:
        print(f"[FAIL] examples under {binary.name}: {passed}/{len(files)} passed in {elapsed:.2f}s")
        for path, detail in failures[:25]:
            print(f"       {path.relative_to(ROOT)}: {detail}")
        if len(failures) > 25:
            print(f"       ... and {len(failures) - 25} more failures")
        return 1
    print(f"[PASS] examples under {binary.name}: {passed}/{len(files)} passed in {elapsed:.2f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
