#!/usr/bin/env python3
"""ThreadSanitizer concurrency gate for async, sync, HTTP, and resolver paths."""

from __future__ import annotations

import argparse
import os
import platform
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tests" / "concurrency" / "fixtures"
TSAN_MARKERS = (
    "ThreadSanitizer",
    "WARNING: ThreadSanitizer",
    "data race",
    "AddressSanitizer",
    "LeakSanitizer",
    "Fatal Runtime Error",
    "[Nevaarize Core Panic]",
    "Segmentation fault",
)


def setarch_prefix() -> list[str] | None:
    arch = platform.machine()
    try:
        probe = subprocess.run(
            ["setarch", arch, "-R", "true"],
            capture_output=True,
            text=True,
            timeout=10,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if probe.returncode != 0:
        return None
    return ["setarch", arch, "-R"]


def run_command(command: list[str], timeout: int = 120) -> tuple[int, str, str]:
    env = os.environ.copy()
    env.setdefault("TSAN_OPTIONS", "halt_on_error=1:second_deadlock_stack=1")
    try:
        proc = subprocess.run(
            command,
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
        return proc.returncode, proc.stdout, proc.stderr
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize ThreadSanitizer gate")
    parser.add_argument("--bin", default="./bin/nevaarize-tsan")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    if not binary.exists():
        print(f"[x] TSan binary not found: {binary}", file=sys.stderr)
        return 1

    prefix = setarch_prefix()
    if prefix is None:
        print("[x] setarch personality unavailable; cannot run TSan reliably", file=sys.stderr)
        return 1

    results: list[tuple[str, bool, str]] = []
    static_scripts = [
        (FIXTURES / "async-sync.nva", "[PASS] tsan-async-sync"),
        (FIXTURES / "http-localhost.nva", "[PASS] tsan-http-localhost"),
        (FIXTURES / "async-errors.nva", "[PASS] tsan-async-errors"),
        (ROOT / "tests/golden/07_async_concurrency.nva", ""),
        (ROOT / "tests/torture/recursion_and_async_torture.nva", ""),
    ]
    for script, marker in static_scripts:
        rc, out, err = run_command([*prefix, str(binary), str(script)])
        combined = out + "\n" + err
        fault = next((m for m in TSAN_MARKERS if m in combined), "")
        ok = rc == 0 and not fault and (not marker or marker in out) and "[FAIL]" not in combined
        detail = fault or ("" if ok else f"exit={rc} output={combined[-240:]!r}")
        results.append((f"tsan {script.name}", ok, detail))

    with tempfile.TemporaryDirectory(prefix="nevaarize-tsan-") as tmp_dir:
        wrapper = Path(tmp_dir) / "nevaarize-tsan-wrapper"
        wrapper.write_text(
            "#!/usr/bin/env bash\nexec "
            + " ".join([prefix[0], prefix[1], prefix[2], str(binary)])
            + ' "$@"\n',
            encoding="utf-8",
        )
        wrapper.chmod(0o755)
        rc, out, err = run_command(
            [sys.executable, str(ROOT / "tests/adversarial/run_resolver.py"),
             "--bin", str(wrapper)],
            timeout=240,
        )
        combined = out + "\n" + err
        fault = next((m for m in TSAN_MARKERS if m in combined), "")
        ok = (rc == 0 and not fault and "[PASS] resolver tests:" in out
              and "[FAIL]" not in out)
        detail = fault or ("" if ok else f"exit={rc} output={combined[-240:]!r}")
        results.append(("tsan resolver and http paths", ok, detail))

    failed = [item for item in results if not item[1]]
    for name, ok, detail in results:
        print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f" ({detail})" if detail else ""))
    if failed:
        return 1
    print(f"[PASS] TSan concurrency gate: {len(results)}/{len(results)} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
