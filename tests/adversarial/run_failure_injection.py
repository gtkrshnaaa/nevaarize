#!/usr/bin/env python3
"""Failure injection and low-memory behavior checks for Nevaarize runtime gates."""

from __future__ import annotations

import argparse
import os
import resource
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def run_script(binary: Path, directory: Path, name: str, source: str,
               env_extra: dict[str, str] | None = None,
               timeout: int = 45, mem_limit_mb: int | None = None) -> tuple[int, str, str, float]:
    import time
    script = directory / f"{name}.nva"
    script.write_text(source, encoding="utf-8")
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    preexec = None
    if mem_limit_mb is not None:
        limit = mem_limit_mb * 1024 * 1024
        def set_limits() -> None:
            resource.setrlimit(resource.RLIMIT_AS, (limit, limit))
        preexec = set_limits
    start = time.monotonic()
    try:
        proc = subprocess.run([str(binary), str(script)], cwd=ROOT, env=env,
                              capture_output=True, text=True, timeout=timeout,
                              preexec_fn=preexec)
        return proc.returncode, proc.stdout.strip(), proc.stderr.strip(), time.monotonic() - start
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT", time.monotonic() - start


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize failure injection suite")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--stress-bin", default=None)
    args = parser.parse_args()
    binaries = [Path(args.bin)]
    if not binaries[0].is_absolute():
        binaries[0] = ROOT / binaries[0]
    if args.stress_bin:
        stress = Path(args.stress_bin)
        if not stress.is_absolute():
            stress = ROOT / stress
        binaries.append(stress)
    for binary in binaries:
        if not binary.exists():
            print(f"[x] Binary not found: {binary}", file=sys.stderr)
            return 1

    liveness_source = """import stdlib string as s
i = 0
while (i < 40) {
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    s.repeat("0123456789", 4000)
    i = i + 1
}
print("TEMP_OK", i)
"""
    oom_source = """import stdlib string as s
import stdlib json as json
import stdlib ai as ai
function fRepeat() {
    try {
        x = s.repeat("x", 5000000)
    } catch (e) { return 1 }
    return 0
}
function fAi() {
    try {
        z = ai.Zeros(100, 100000)
    } catch (e) { return 1 }
    return 0
}
function fSplit() {
    large = s.repeat("a,", 100000)
    try {
        parts = s.split(large, ",")
    } catch (e) { return 1 }
    return 0
}
function fJson() {
    jsonText = "[" + s.repeat("1,", 100000) + "1]"
    try {
        obj = json.ParseJSONString(jsonText)
    } catch (e) { return 1 }
    return 0
}
print("OOM", fRepeat(), fAi(), fSplit(), fJson())
"""
    map_source = """import stdlib string as s
function fMap() {
    m = {}
    i = 0
    try {
        while (i < 200000) {
            m["key" + i] = i
            i = i + 1
        }
    } catch (e) { return 1 }
    return 0
}
print("MAP", fMap())
"""
    mmap_source = """import stdlib string as s
caught = 0
try {
    huge = s.repeat("x", 200000000)
} catch (e) { caught = 1 }
print("MMAP", caught)
"""
    depth_source = """function descend(n) {
    if (n <= 0) { return 0 }
    return 1 + descend(n - 1)
}
caught = 0
try {
    v = descend(1000)
} catch (e) { caught = 1 }
print("DEPTH", caught)
"""

    results: list[tuple[str, bool, str]] = []
    with tempfile.TemporaryDirectory(prefix="nevaarize-failure-") as tmp_dir:
        tmp = Path(tmp_dir)
        for binary in binaries:
            label = binary.name
            rc, out, err, elapsed = run_script(
                binary, tmp, f"{label}-liveness", liveness_source,
                {"NEVAARIZE_MAX_MEMORY_BYTES": "262144"}, timeout=45)
            ok = rc == 0 and out == "TEMP_OK 40"
            results.append((f"{label}: dead temp slot liveness under 256KB budget", ok,
                            "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f}s err={err[:200]!r}"))

            rc, out, err, elapsed = run_script(
                binary, tmp, f"{label}-oom", oom_source,
                {"NEVAARIZE_MAX_MEMORY_BYTES": "786432"}, timeout=45)
            ok = rc == 0 and out == "OOM 1 1 1 1"
            results.append((f"{label}: helper OOM caught cleanly", ok,
                            "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f}s err={err[:200]!r}"))

            rc, out, err, elapsed = run_script(
                binary, tmp, f"{label}-map", map_source,
                {"NEVAARIZE_MAX_MEMORY_BYTES": "524288"}, timeout=45)
            ok = rc == 0 and out == "MAP 1"
            results.append((f"{label}: map growth OOM caught cleanly", ok,
                            "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f}s err={err[:200]!r}"))

            if "asan" not in binary.name:
                rc, out, err, elapsed = run_script(
                    binary, tmp, f"{label}-mmap", mmap_source,
                    {"NEVAARIZE_MAX_MEMORY_BYTES": ""}, timeout=45, mem_limit_mb=128)
                ok = rc == 0 and out == "MMAP 1"
                results.append((f"{label}: mmap failure caught cleanly under RLIMIT_AS", ok,
                                "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f}s err={err[:200]!r}"))

            rc, out, err, elapsed = run_script(
                binary, tmp, f"{label}-depth", depth_source,
                {"NEVAARIZE_MAX_CALL_DEPTH": "16"}, timeout=45)
            ok = rc == 0 and out == "DEPTH 1"
            results.append((f"{label}: call-depth boundary caught cleanly", ok,
                            "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f}s err={err[:200]!r}"))

    failed = [r for r in results if not r[1]]
    for name, ok, detail in results:
        print(f"[{'PASS' if ok else 'FAIL'}] failure-injection: {name}" + (f" ({detail})" if detail else ""))
    if failed:
        return 1
    print(f"[PASS] failure injection: {len(results)}/{len(results)} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
