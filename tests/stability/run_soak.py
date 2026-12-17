#!/usr/bin/env python3
"""Bounded-memory mixed-lifetime soak checks across release and sanitizer builds."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOAK = ROOT / "tests" / "stability" / "fixtures" / "soak" / "01-mixed-lifetime-soak.nva"
MARKER = "[PASS] stability-soak"
FAULT_MARKERS = (
    "AddressSanitizer",
    "LeakSanitizer",
    "UndefinedBehaviorSanitizer",
    "ThreadSanitizer",
    "Fatal Runtime Error",
    "[Nevaarize Core Panic]",
    "Segmentation fault",
    "terminate called",
    "GC invariant violation",
)
MAX_RSS_RE = re.compile(r"NEVAARIZE_MAXRSS_KB=(\d+)")


def resolve(path: str) -> Path:
    candidate = Path(path)
    if not candidate.is_absolute():
        candidate = ROOT / candidate
    return candidate


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize bounded memory soak")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--stress-bin", default="./bin/nevaarize-stress-gc")
    parser.add_argument("--asan-bin", default="./bin/nevaarize-asan")
    parser.add_argument("--max-rss-kb", type=int, default=98304)
    parser.add_argument("--memory-budget", type=int, default=4194304)
    args = parser.parse_args()

    binaries = {
        "release": (resolve(args.bin), {"jn": False}),
        "no-opt": (resolve(args.bin), {"extra": ["--jit-no-opt"], "rss": True}),
        "stress-gc": (resolve(args.stress_bin), {"env": {"NEVAARIZE_GC_VERIFY": "1"}}),
        "asan": (resolve(args.asan_bin), {"env": {"ASAN_OPTIONS": "quarantine_size_mb=16:detect_leaks=1"}}),
    }
    missing = [label for label, (path, _) in binaries.items() if not path.exists()]
    if missing:
        print(f"[x] Missing binaries: {', '.join(missing)}", file=sys.stderr)
        return 1

    time_program = Path("/usr/bin/time")
    use_time = time_program.exists()
    checks: list[tuple[str, bool, str]] = []
    for label, (binary, config) in binaries.items():
        command: list[str] = []
        if use_time and config.get("rss", True):
            command.extend([str(time_program), "-f", "NEVAARIZE_MAXRSS_KB=%M"])
        command.append(str(binary))
        command.extend(config.get("extra", []))
        command.append(str(SOAK))
        env = os.environ.copy()
        env["NEVAARIZE_MAX_MEMORY_BYTES"] = str(args.memory_budget)
        env.update(config.get("env", {}))
        try:
            proc = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                                  text=True, timeout=120)
            rc, out, err, timed_out = proc.returncode, proc.stdout, proc.stderr, False
        except subprocess.TimeoutExpired:
            rc, out, err, timed_out = 124, "", "timeout", True

        combined = out + "\n" + err
        fault = next((m for m in FAULT_MARKERS if m in combined), "")
        detail = fault or ("timed out" if timed_out else "")
        ok = not detail and rc == 0 and MARKER in out and "[FAIL]" not in combined
        rss_match = MAX_RSS_RE.search(err)
        if rss_match and config.get("rss", True):
            rss_kb = int(rss_match.group(1))
            if rss_kb > args.max_rss_kb:
                ok = False
                detail = f"peak RSS {rss_kb} KB exceeds {args.max_rss_kb} KB"
        if not ok and not detail:
            detail = f"exit={rc} output={combined[-240:]!r}"
        checks.append((label, ok, detail))

    failed = [item for item in checks if not item[1]]
    for label, ok, detail in checks:
        print(f"[{'PASS' if ok else 'FAIL'}] soak {label}" + (f" ({detail})" if detail else ""))
    if failed:
        return 1
    print(f"[PASS] bounded memory soak: {len(checks)}/{len(checks)} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
