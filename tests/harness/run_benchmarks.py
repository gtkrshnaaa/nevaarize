#!/usr/bin/env python3
"""Sandbox benchmark runner for Nevaarize stdlib and JSON harness."""

import json
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / "bin" / "nevaarize"
BENCH_STDLIB = ROOT / "tests" / "harness" / "benchStdlib.nva"
HARNESS = ROOT / "docs" / "harness" / "echoHarness.nva"
PY_HARNESS = ROOT / "tests" / "harness" / "reference_echo.py"


def run_measured(args):
    with tempfile.NamedTemporaryFile("w+", delete=False) as tf:
        time_file = tf.name
    cmd = ["/usr/bin/time", "-f", "MAXRSS_KB=%M", "-o", time_file] + args
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    rss = 0
    try:
        with open(time_file) as f:
            for line in f:
                if line.startswith("MAXRSS_KB="):
                    rss = int(line.split("=", 1)[1].strip())
    finally:
        try:
            os.unlink(time_file)
        except OSError:
            pass
    return proc, rss


def parse_kv(output):
    values = {}
    for token in re.findall(r"([A-Za-z0-9_]+)=\s*(-?[0-9]+)", output):
        values[token[0]] = int(token[1])
    return values


def bench_stdlib():
    proc, rss = run_measured([str(BINARY), str(BENCH_STDLIB)])
    if proc.returncode != 0:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise SystemExit("benchStdlib failed")
    values = parse_kv(proc.stdout)
    values["process_rss_kb"] = rss
    return values


def bench_harness_roundtrip():
    env = os.environ.copy()
    proc = subprocess.Popen(
        [str(BINARY), str(HARNESS)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
        env=env,
    )
    n = 300
    start = time.perf_counter()
    for i in range(n):
        request = {"jsonrpc": "2.0", "id": i, "method": "echo", "params": {"n": i, "tag": "bench"}}
        proc.stdin.write(json.dumps(request, separators=(",", ":")) + "\n")
        proc.stdin.flush()
        response = proc.stdout.readline()
        if not response:
            raise SystemExit("harness ended early")
        parsed = json.loads(response)
        if parsed.get("result", {}).get("n") != i:
            raise SystemExit("harness response mismatch")
    elapsed_ms = (time.perf_counter() - start) * 1000.0
    proc.stdin.write('{"jsonrpc":"2.0","id":999,"method":"system.shutdown"}\n')
    proc.stdin.flush()
    proc.stdout.readline()
    proc.stdin.close()
    proc.wait(timeout=5)
    return {
        "messages": n,
        "elapsed_ms": elapsed_ms,
        "messages_per_sec": n / (elapsed_ms / 1000.0),
        "rss_kb": 0,
    }


def bench_python_reference():
    n = 300
    proc = subprocess.Popen(
        [sys.executable, str(PY_HARNESS)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    start = time.perf_counter()
    for i in range(n):
        request = {"jsonrpc": "2.0", "id": i, "method": "echo", "params": {"n": i, "tag": "bench"}}
        proc.stdin.write(json.dumps(request, separators=(",", ":")) + "\n")
        proc.stdin.flush()
        response = proc.stdout.readline()
        if not response:
            raise SystemExit("python reference ended early")
        parsed = json.loads(response)
        if parsed.get("result", {}).get("n") != i:
            raise SystemExit("python reference response mismatch")
    elapsed_ms = (time.perf_counter() - start) * 1000.0
    proc.stdin.write('{"jsonrpc":"2.0","id":999,"method":"system.shutdown"}\n')
    proc.stdin.flush()
    proc.stdout.readline()
    proc.stdin.close()
    proc.wait(timeout=5)
    return {
        "messages": n,
        "elapsed_ms": elapsed_ms,
        "messages_per_sec": n / (elapsed_ms / 1000.0),
    }


def bench_python_json():
    doc = '{"data":"' + ("abcdefghij" * 100) + '","n":42}'
    n = 1000
    start = time.perf_counter()
    parsed = None
    for _ in range(n):
        parsed = json.loads(doc)
    parse_ms = (time.perf_counter() - start) * 1000.0
    start = time.perf_counter()
    out = ""
    for _ in range(n):
        out = json.dumps(parsed, separators=(",", ":"))
    stringify_ms = (time.perf_counter() - start) * 1000.0
    return {"parse_ms": parse_ms, "stringify_ms": stringify_ms, "bytes": len(out)}


def main():
    if not BINARY.exists():
        print("[x] binary missing", file=sys.stderr)
        return 1
    stdlib = bench_stdlib()
    harness = bench_harness_roundtrip()
    python_ref = bench_python_reference()
    python_json = bench_python_json()
    report = {
        "nevaarize": stdlib,
        "harness_roundtrip": harness,
        "python_reference": python_ref,
        "python_json": python_json,
    }
    print("=== Nevaarize Stdlib Benchmarks ===")
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
