#!/usr/bin/env python3
"""Headless JSON harness protocol and stdlib verification runner."""

import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / "bin" / "nevaarize"
HARNESS = ROOT / "examples" / "harness" / "echoHarness.nva"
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

    send(proc, {"jsonrpc": "2.0", "id": 6, "method": "session.create", "params": {"id": "s-1"}})
    msg = read_json(proc)
    check(msg and msg.get("result", {}).get("created") == 1, "session create response", failures)
    send(proc, {"jsonrpc": "2.0", "id": 60, "method": "session.close", "params": {"id": "s-1"}})
    msg = read_json(proc)
    check(msg and msg.get("result", {}).get("closed") == 1, "session close response", failures)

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


def read_until(proc, predicate, max_lines=300):
    seen = []
    for _ in range(max_lines):
        obj = read_json(proc)
        if obj is None:
            return None, seen
        if predicate(obj):
            return obj, seen
        seen.append(obj)
    return None, seen


def run_jobs_and_cancel():
    failures = []
    proc = start_harness()
    events = []

    send(proc, {"jsonrpc": "2.0", "id": 1, "method": "job.setMaxConcurrent", "params": {"maxJobs": 1}})
    msg, seen = read_until(proc, lambda o: o.get("id") == 1)
    events.extend(seen)
    check(msg and msg.get("result", {}).get("maxJobs") == 1, "job concurrency config", failures)

    send(proc, {"jsonrpc": "2.0", "id": 2, "method": "job.submit", "params": {"jobId": "job-a", "steps": 150}})
    msg, seen = read_until(proc, lambda o: o.get("id") == 2)
    events.extend(seen)
    check(msg and msg.get("result", {}).get("accepted") == 1, "job submit accepted", failures)

    send(proc, {"jsonrpc": "2.0", "id": 3, "method": "job.submit", "params": {"jobId": "job-b", "steps": 5}})
    msg, seen = read_until(proc, lambda o: o.get("id") == 3)
    events.extend(seen)
    check(msg and msg.get("error", {}).get("code") == -32000 and msg.get("error", {}).get("message") == "overloaded", "job backpressure rejection", failures)

    send(proc, {"jsonrpc": "2.0", "id": 4, "method": "job.cancel", "params": {"jobId": "job-a"}})
    msg, seen = read_until(proc, lambda o: o.get("id") == 4)
    events.extend(seen)
    check(msg and msg.get("result", {}).get("cancelled") == 1, "active job cancel response", failures)

    cancelled_event = None
    for obj in events:
        if obj.get("method") == "event.job" and obj.get("params", {}).get("jobId") == "job-a" and obj.get("params", {}).get("status") == "cancelled":
            cancelled_event = obj
            break
    if cancelled_event is None:
        cancelled_event, seen = read_until(
            proc,
            lambda o: o.get("method") == "event.job" and o.get("params", {}).get("jobId") == "job-a" and o.get("params", {}).get("status") == "cancelled",
            max_lines=300,
        )
        events.extend(seen)
    check(cancelled_event is not None, "job cancellation event", failures)

    send(proc, {"jsonrpc": "2.0", "id": 5, "method": "system.shutdown"})
    msg, seen = read_until(proc, lambda o: o.get("id") == 5)
    check(msg and msg.get("result", {}).get("shutdown") == 1, "job test shutdown", failures)
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("job test exit")
    if failures:
        print(f"[FAIL] job tests: {len(failures)} failures")
        for item in failures:
            print("  -", item)
        return False
    print("[PASS] job tests")
    return True


def run_unix_transport():
    failures = []
    socket_path = f"/tmp/nva_harness_{os.getpid()}.sock"
    try:
        os.unlink(socket_path)
    except OSError:
        pass
    env = os.environ.copy()
    env["HARNESS_TRANSPORT"] = "unix"
    env["HARNESS_SOCKET_PATH"] = socket_path
    proc = subprocess.Popen(
        [str(BINARY), str(HARNESS)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
    )
    ready = False
    for _ in range(200):
        if os.path.exists(socket_path):
            ready = True
            break
        if proc.poll() is not None:
            break
        time.sleep(0.01)
    check(ready, "unix socket path created", failures)
    if ready:
        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            client.settimeout(5)
            client.connect(socket_path)
            stream = client.makefile("rw", encoding="utf-8", newline="\n")
            stream.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "system.ping"}) + "\n")
            stream.flush()
            line = stream.readline()
            try:
                msg = json.loads(line)
            except Exception:
                msg = {}
            check(msg.get("result", {}).get("ok") == 1, "unix socket ping response", failures)
            stream.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "system.shutdown"}) + "\n")
            stream.flush()
            line = stream.readline()
            try:
                msg = json.loads(line)
            except Exception:
                msg = {}
            check(msg.get("result", {}).get("shutdown") == 1, "unix socket shutdown response", failures)
            stream.close()
        finally:
            client.close()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("unix transport exit")
    else:
        check(proc.returncode == 0, "unix transport exit code", failures)
    if os.path.exists(socket_path):
        failures.append("unix socket path not cleaned")
    if failures:
        print(f"[FAIL] unix transport test: {len(failures)} failures")
        for item in failures:
            print("  -", item)
        return False
    print("[PASS] unix transport test")
    return True


def run_http_transport():
    failures = []
    script = ROOT / "examples" / "harness" / "httpHarness.nva"
    proc = subprocess.Popen(
        [str(BINARY), str(script)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    port_line = proc.stdout.readline().strip()
    import re
    match = re.search(r"HARNESS_HTTP_PORT=(\d+)", port_line)
    if not match:
        failures.append("http harness port line missing")
        proc.kill()
        port = None
    else:
        port = int(match.group(1))
    if port is not None:
        import urllib.request
        import urllib.error
        def post(payload):
            data = payload.encode("utf-8") if isinstance(payload, str) else payload
            req = urllib.request.Request(
                f"http://127.0.0.1:{port}/rpc",
                data=data,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=5) as resp:
                return resp.status, resp.read().decode("utf-8")
        try:
            status, body = post(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "system.ping"}))
            msg = json.loads(body)
            check(status == 200 and msg.get("result", {}).get("ok") == 1, "http ping response", failures)
            status, body = post(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "echo", "params": {"x": [1, 2]}}))
            msg = json.loads(body)
            check(status == 200 and msg.get("result") == {"x": [1, 2]}, "http echo response", failures)
            status, body = post("{bad")
            msg = json.loads(body)
            check(status == 200 and msg.get("error", {}).get("code") == -32700, "http invalid json rejected", failures)
        except Exception as exc:
            failures.append(f"http transport request failed: {exc}")
    try:
        proc.stdin.write("\n")
        proc.stdin.flush()
        proc.stdin.close()
    except Exception:
        pass
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        failures.append("http transport exit")
    if failures:
        print(f"[FAIL] http transport test: {len(failures)} failures")
        for item in failures:
            print("  -", item)
        return False
    print("[PASS] http transport test")
    return True


def run_worker_isolation():
    failures = []
    script = ROOT / "tests" / "harness" / "workerTest.nva"
    proc = subprocess.run([str(BINARY), str(script)], capture_output=True, text=True, timeout=15)
    if proc.returncode != 0:
        failures.append("worker parent exited nonzero")
    try:
        report = json.loads(proc.stdout.strip().splitlines()[-1])
    except Exception:
        report = {}
    echo = report.get("echo", {})
    crash = report.get("crash", {})
    slow = report.get("slow", {})
    check(echo.get("exitCode") == 0 and "worker:hello" in echo.get("stdout", ""), "worker echo isolation", failures)
    check(crash.get("exitCode", 0) != 0 and crash.get("timedOut") is False, "worker crash containment", failures)
    check(slow.get("timedOut") is True and slow.get("exitCode") == 137, "worker timeout containment", failures)
    if failures:
        print(f"[FAIL] worker isolation test: {len(failures)} failures")
        for item in failures:
            print("  -", item)
        return False
    print("[PASS] worker isolation test")
    return True


def run_capability_sandbox():
    failures = []
    script = ROOT / "tests" / "harness" / "capabilityTest.nva"
    env = os.environ.copy()
    env["NEVAARIZE_TEST_ENV"] = "ok"
    proc = subprocess.run([str(BINARY), str(script)], capture_output=True, text=True, timeout=15, env=env)
    output = proc.stdout + proc.stderr
    check(proc.returncode == 0 and "[PASS]" in output and "[FAIL]" not in output, "capability sandbox", failures)
    if failures:
        print("[FAIL] capability test")
        print(output[-1000:])
        return False
    print("[PASS] capability test")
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
    ok = run_jobs_and_cancel() and ok
    ok = run_unix_transport() and ok
    ok = run_http_transport() and ok
    ok = run_worker_isolation() and ok
    ok = run_capability_sandbox() and ok
    ok = run_invalid_utf8() and ok
    ok = run_async_frames() and ok
    ok = run_truncation_and_eof() and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
