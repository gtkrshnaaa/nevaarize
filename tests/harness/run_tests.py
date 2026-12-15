#!/usr/bin/env python3
"""Headless JSON harness protocol and stdlib verification runner."""

import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / "bin" / "nevaarize"
HARNESS = ROOT / "docs" / "harness" / "echoHarness.nva"
UNIT = ROOT / "tests" / "harness" / "unitStdlib.nva"


def run_unit():
    proc = subprocess.run([str(BINARY), str(UNIT)], capture_output=True, text=True, timeout=30)
    output = proc.stdout + proc.stderr
    if proc.returncode != 0 or "[PASS]" not in output or "[FAIL]" in output:
        print("[FAIL] unitStdlib")
        print(output[-2000:])
        return False
    print("[PASS] unitStdlib")
    limit_script = ROOT / "tests" / "harness" / "limitBuffer.nva"
    env = os.environ.copy()
    env["NEVAARIZE_BUFFER_MAX_BYTES"] = "64"
    proc = subprocess.run([str(BINARY), str(limit_script)], capture_output=True, text=True, timeout=30, env=env)
    output = proc.stdout + proc.stderr
    if proc.returncode != 0 or "[PASS]" not in output or "[FAIL]" in output:
        print("[FAIL] bufferLimit")
        print(output[-2000:])
        return False
    print("[PASS] bufferLimit")
    return True


def start_harness(extra_env=None):
    env = os.environ.copy()
    if extra_env:
        env.update(extra_env)
    return subprocess.Popen(
        [str(BINARY), str(HARNESS)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
    )


def send(proc, obj):
    line = obj if isinstance(obj, str) else json.dumps(obj, separators=(",", ":"))
    proc.stdin.write(line + "\n")
    proc.stdin.flush()


def read_json(proc):
    line = proc.stdout.readline()
    if not line:
        return None
    try:
        return json.loads(line)
    except json.JSONDecodeError:
        return {"__raw__": line}


def check(cond, label, failures):
    if not cond:
        print(f"[FAIL] {label}")
        failures.append(label)


def run_protocol():
    failures = []
    proc = start_harness()
    send(proc, {"jsonrpc": "2.0", "id": 1, "method": "system.ping"})
    msg = read_json(proc)
    check(msg and msg.get("id") == 1 and msg.get("result", {}).get("ok") == 1, "ping response", failures)

    send(proc, {"jsonrpc": "2.0", "id": 2, "method": "echo", "params": {"nested": [1, "two", True, None]}})
    msg = read_json(proc)
    check(msg and msg.get("result") == {"nested": [1, "two", True, None]}, "echo roundtrip", failures)

    send(proc, {"jsonrpc": "2.0", "id": 3, "method": "system.capabilities"})
    msg = read_json(proc)
    methods = msg.get("result", {}).get("methods", []) if msg else []
    check("stream.echo" in methods and "system.shutdown" in methods, "capabilities contract", failures)

    send(proc, {"jsonrpc": "2.0", "id": 4, "method": "stream.echo"})
    event1 = read_json(proc)
    event2 = read_json(proc)
    final = read_json(proc)
    check(event1 and event1.get("method") == "event.chunk" and event1.get("params", {}).get("seq") == 1, "stream event one", failures)
    check(event2 and event2.get("method") == "event.chunk" and event2.get("params", {}).get("seq") == 2, "stream event two", failures)
    check(final and final.get("id") == 4 and final.get("result", {}).get("streamed") == 2, "stream final response", failures)

    send(proc, "{malformed json")
    msg = read_json(proc)
    check(msg and msg.get("error", {}).get("code") == -32700 and "byte" in msg["error"].get("message", ""), "malformed frame error", failures)

    deep = "[" * 600 + "]" * 600
    send(proc, "{\"id\": 90, \"method\": \"echo\", \"params\": " + deep + "}")
    msg = read_json(proc)
    check(msg and msg.get("error", {}).get("code") == -32700 and "depth" in msg["error"].get("message", ""), "deep json rejected", failures)

    send(proc, "{\"id\":1,\"method\":\"echo\"} trailing")
    msg = read_json(proc)
    check(msg and msg.get("error", {}).get("code") == -32700 and "trailing" in msg["error"].get("message", ""), "trailing JSON rejected", failures)

    send(proc, {"jsonrpc": "2.0", "id": 5, "method": "missing.method"})
    msg = read_json(proc)
    check(msg and msg.get("error", {}).get("code") == -32601, "unknown method error", failures)

    send(proc, {"jsonrpc": "2.0", "id": 6, "method": "job.cancel", "params": {"jobId": "job-9"}})
    msg = read_json(proc)
    check(msg and msg.get("result", {}).get("cancelled") == 1, "job cancel response", failures)

    send(proc, {"jsonrpc": "2.0", "id": 7, "method": "system.metrics"})
    msg = read_json(proc)
    metrics = msg.get("result", {}) if msg else {}
    check(metrics.get("requests", 0) >= 6 and metrics.get("linesRead", 0) >= 7, "metrics counters", failures)

    send(proc, {"jsonrpc": "2.0", "id": 8, "method": "system.shutdown"})
    msg = read_json(proc)
    check(msg and msg.get("result", {}).get("shutdown") == 1, "shutdown response", failures)
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("shutdown exit")
    else:
        check(proc.returncode == 0, "shutdown exit code", failures)

    if failures:
        print(f"[FAIL] protocol tests: {len(failures)} failures")
        return False
    print("[PASS] protocol tests")
    return True


def run_invalid_utf8():
    failures = []
    env = os.environ.copy()
    proc = subprocess.Popen(
        [str(BINARY), str(HARNESS)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    proc.stdin.write(b"{\"id\":1,\"method\":\"echo\",\"params\":\"\xff\"}\n")
    proc.stdin.flush()
    line = proc.stdout.readline()
    try:
        msg = json.loads(line.decode("utf-8"))
    except Exception:
        msg = {}
    check(msg.get("error", {}).get("code") == -32700 and "UTF-8" in msg.get("error", {}).get("message", ""), "invalid utf8 rejected", failures)
    shutdown = b"{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"system.shutdown\"}\n"
    proc.stdin.write(shutdown)
    proc.stdin.flush()
    proc.stdin.close()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("invalid utf8 exit")
    if failures:
        print(f"[FAIL] invalid utf8 test: {len(failures)} failures")
        return False
    print("[PASS] invalid utf8 test")
    return True


def run_async_frames():
    failures = []
    script = ROOT / "tests" / "harness" / "asyncFrames.nva"
    proc = subprocess.run([str(BINARY), str(script)], capture_output=True, text=True, timeout=30)
    if proc.returncode != 0:
        failures.append("async frames exit")
    seen = set()
    for line in proc.stdout.splitlines():
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            failures.append("corrupted concurrent frame")
            continue
        key = (obj.get("worker"), obj.get("seq"))
        if key in seen:
            failures.append("duplicate concurrent frame")
        seen.add(key)
    if len(seen) != 75:
        failures.append("missing concurrent frames")
    if "ASYNC_DONE=30,45" not in proc.stderr:
        failures.append("async completion log missing")
    if failures:
        print(f"[FAIL] async frame test: {len(failures)} failures")
        return False
    print("[PASS] async frame test")
    return True


def run_truncation_and_eof():
    failures = []
    proc = start_harness({"NEVAARIZE_HARNESS_MAX_LINE_BYTES": "32"})
    send(proc, "{\"id\":1,\"method\":\"echo\",\"params\":\"" + ("x" * 80) + "\"}")
    msg = read_json(proc)
    check(msg and msg.get("error", {}).get("message") == "frame_too_large", "oversized frame rejection", failures)
    send(proc, {"id": 2, "method": "echo"})
    msg = read_json(proc)
    check(msg and msg.get("id") == 2 and msg.get("result") == {}, "harness recovers after oversized frame", failures)
    proc.stdin.close()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("eof exit")
    else:
        check(proc.returncode == 0, "eof clean exit", failures)
    if failures:
        print(f"[FAIL] truncation/eof tests: {len(failures)} failures")
        return False
    print("[PASS] truncation/eof tests")
    return True


def main():
    if not BINARY.exists():
        print("[x] binary missing", file=sys.stderr)
        return 1
    ok = run_unit()
    ok = run_protocol() and ok
    ok = run_invalid_utf8() and ok
    ok = run_async_frames() and ok
    ok = run_truncation_and_eof() and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
