#!/usr/bin/env python3
"""Computational adequacy verification suite for Nevaarize.

Executes deterministic semantics, differential oracle parity, system and
network surfaces, synchronization, capability isolation, configurable resource
policies, universality witnesses, backend hardening/operations checks, and
regression gates. Prints a weighted 100/100 rate only when every executed check
passes.
"""

from __future__ import annotations

import os
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / "bin" / "nevaarize"
POSITIVE = ROOT / "tests" / "adequacy" / "positive"
UNIVERSALITY = ROOT / "tests" / "adequacy" / "universality"
FIXTURES = ROOT / "tests" / "adequacy" / "fixtures"


def run(cmd: list[str], env_extra: dict[str, str] | None = None, timeout: int = 90):
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    return subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True, timeout=timeout)


def script_cmd(script: Path, mode: str | None = None) -> list[str]:
    cmd = [str(BINARY)]
    if mode:
        cmd.append(mode)
    cmd.append(str(script))
    return cmd


def check_marker(result, marker: str) -> tuple[bool, str]:
    combined = result.stdout + result.stderr
    ok = result.returncode == 0 and marker in result.stdout and "[FAIL]" not in combined
    return ok, ("" if ok else f"exit={result.returncode} stdout={result.stdout[-300:]!r} stderr={result.stderr[-300:]!r}")


def check_negative(result, needle: str) -> tuple[bool, str]:
    combined = result.stdout + result.stderr
    ok = result.returncode != 0 and 0 < result.returncode < 128 and needle in combined
    return ok, ("" if ok else f"exit={result.returncode} stderr={result.stderr[-300:]!r}")


def semantic_checks():
    results = []
    scripts = [
        ("01-conversions.nva", "[PASS] conversions", {}),
        ("02-map-keys.nva", "[PASS] mapKeys", {}),
        ("03-strings-utf8.nva", "[PASS] stringsUtf8", {}),
        ("04-binary-system.nva", "[PASS] binarySystem", {}),
        ("05-network.nva", "[PASS] network", {}),
        ("06-sync.nva", "[PASS] sync", {}),
        ("07-capabilities.nva", "[PASS] capabilities", {}),
        ("08-async-gc-cycles.nva", "[PASS] asyncGcCycles", {}),
        ("09-parser-depth.nva", "[PASS] parserDepth", {}),
        ("10-json-limits.nva", "[PASS] jsonLimits", {}),
        ("11-buffer-limits.nva", "[PASS] bufferLimits", {
            "NEVAARIZE_BUFFER_MAX_BYTES": "64",
            "NEVAARIZE_BUFFER_MAX_TOTAL_BYTES": "96",
        }),
        ("12-handle-limits.nva", "[PASS] handleLimits", {"NEVAARIZE_MAX_HANDLES": "4"}),
        ("13-recursion-depth.nva", "[PASS] recursionDepth", {}),
        ("15-large-json.nva", "[PASS] largeJson", {}),
        ("16-modules-hardening.nva", "[PASS] modulesHardening", {}),
    ]
    for name, marker, env in scripts:
        script = POSITIVE / name
        modes = [None, "--jit-no-opt", "--eval-oracle"]
        outputs = []
        for mode in modes:
            try:
                res = run(script_cmd(script, mode), env_extra=env, timeout=120)
            except subprocess.TimeoutExpired:
                results.append((f"{name} {mode or 'jit'} timed out", False))
                outputs = []
                break
            ok, detail = check_marker(res, marker)
            results.append((f"{name} {mode or 'jit'}", ok, detail))
            outputs.append(res.stdout)
        if len(outputs) == 3:
            parity = outputs[0] == outputs[1] == outputs[2]
            results.append((f"{name} differential parity", parity,
                            "" if parity else "stdout diverged across execution modes"))
    for mode in [None, "--eval-oracle"]:
        cmd = [str(BINARY)]
        if mode:
            cmd.append(mode)
        cmd.extend([str(FIXTURES / "argsEcho.nva"), "alpha", "beta"])
        try:
            res = run(cmd, timeout=30)
        except subprocess.TimeoutExpired:
            results.append((f"CLI args {mode or 'jit'} timeout", False))
        else:
            ok = res.returncode == 0 and res.stdout.strip() == "2 alpha beta"
            results.append((f"CLI args forwarded {mode or 'jit'}", ok, "" if ok else res.stdout[-200:]))
    for mode in [None, "--eval-oracle"]:
        cmd = script_cmd(FIXTURES / "exitCode.nva", mode)
        try:
            res = run(cmd, timeout=30)
        except subprocess.TimeoutExpired:
            results.append((f"explicit exit {mode or 'jit'} timeout", False))
        else:
            ok = res.returncode == 7 and "unreachable" not in res.stdout
            results.append((f"explicit exit code {mode or 'jit'}", ok, "" if ok else f"exit={res.returncode} out={res.stdout!r}"))
    return results


def resource_checks():
    results = []
    # Catchable GC heap memory budget via explicit resource policy.
    try:
        res = run(script_cmd(POSITIVE / "14-oom-budget.nva"), env_extra={"NEVAARIZE_MAX_MEMORY_BYTES": "4194304"}, timeout=60)
    except subprocess.TimeoutExpired:
        results.append(("oom-budget timeout", False))
    else:
        ok, detail = check_marker(res, "[PASS] oomBudget")
        results.append(("oom-budget catches allocation failure", ok, detail))

    # Parser depth is configurable and rejects cleanly when lowered.
    try:
        res = run(script_cmd(POSITIVE / "09-parser-depth.nva"), env_extra={"NEVAARIZE_MAX_PARSE_DEPTH": "32"})
    except subprocess.TimeoutExpired:
        results.append(("parser-limit timeout", False))
    else:
        ok, detail = check_negative(res, "Maximum expression nesting depth exceeded")
        results.append(("parser depth env limit enforced", ok, detail))

    # JIT recursion depth policy is configurable and fails loudly.
    try:
        res = run(script_cmd(POSITIVE / "13-recursion-depth.nva"), env_extra={"NEVAARIZE_MAX_CALL_DEPTH": "10"})
    except subprocess.TimeoutExpired:
        results.append(("call-depth jit timeout", False))
    else:
        ok, detail = check_negative(res, "Maximum call stack depth exceeded")
        results.append(("JIT call depth env limit enforced", ok, detail))

    try:
        res = run(script_cmd(POSITIVE / "13-recursion-depth.nva", "--eval-oracle"),
                  env_extra={"NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH": "10"})
    except subprocess.TimeoutExpired:
        results.append(("call-depth oracle timeout", False))
    else:
        ok, detail = check_negative(res, "Maximum call stack depth exceeded")
        results.append(("evaluator call depth env limit enforced", ok, detail))

    # Buffer byte cap returns deterministic typed failure without crashing.
    try:
        res = run(script_cmd(POSITIVE / "12-handle-limits.nva"),
                  env_extra={"NEVAARIZE_MAX_HANDLES": "2"})
    except subprocess.TimeoutExpired:
        results.append(("handle limit timeout", False))
    else:
        # Script expects 4 handles, with cap 2 it must not report PASS.
        ok = res.returncode == 0 and "[FAIL]" in res.stdout
        results.append(("handle cap is observable and safe", ok, "" if ok else res.stdout[-200:]))
    return results


def universality_checks():
    results = []
    for script in sorted(UNIVERSALITY.glob("*.nva")):
        marker = "[PASS] " + ("rule110" if "rule110" in script.name else "brainfuck")
        outputs = []
        for mode in [None, "--jit-no-opt", "--eval-oracle"]:
            try:
                res = run(script_cmd(script, mode), timeout=120)
            except subprocess.TimeoutExpired:
                results.append((f"{script.name} {mode or 'jit'} timeout", False))
                outputs = []
                break
            ok, detail = check_marker(res, marker)
            results.append((f"{script.name} {mode or 'jit'}", ok, detail))
            outputs.append(res.stdout)
        if len(outputs) == 3:
            parity = outputs[0] == outputs[1] == outputs[2]
            results.append((f"{script.name} differential parity", parity, "" if parity else "diverged"))
    return results


def http_checks():
    results = []
    fixture = FIXTURES / "httpAdequacyServer.nva"

    def start_server(env_extra=None):
        env = os.environ.copy()
        if env_extra:
            env.update(env_extra)
        proc = subprocess.Popen([str(BINARY), str(fixture)], cwd=ROOT, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        port_line = proc.stdout.readline().strip() if proc.stdout else ""
        if not port_line.isdigit():
            proc.kill()
            proc.wait(timeout=5)
            return None, None, f"bad port line {port_line!r}"
        return proc, int(port_line), ""

    def request(port: int, method: str, path: str, body: bytes = b""):
        conn = socket.create_connection(("127.0.0.1", port), timeout=5)
        try:
            headers = f"{method} {path} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
            if body or method == "POST":
                headers += f"Content-Length: {len(body)}\r\n"
            raw = headers.encode() + b"\r\n" + body
            conn.sendall(raw)
            chunks = []
            while True:
                data = conn.recv(65536)
                if not data:
                    break
                chunks.append(data)
            response = b"".join(chunks)
            head, _, payload = response.partition(b"\r\n\r\n")
            status = head.split(b"\r\n", 1)[0] if head else b""
            return status, payload
        finally:
            conn.close()

    proc, port, err = start_server()
    if proc is None:
        results.append(("HTTP server starts", False, err))
        return results
    try:
        status, body = request(port, "GET", "/hello")
        results.append(("HTTP GET route", status.startswith(b"HTTP/1.1 200") and body == b"hello",
                        "" if body == b"hello" else repr(body[:80])))
        binary_body = b"bin\x00data\xff"
        status, body = request(port, "POST", "/echo", binary_body)
        ok = status.startswith(b"HTTP/1.1 200") and body == b"echo:" + binary_body
        results.append(("HTTP binary body roundtrip", ok, "" if ok else repr(body[:80])))

        conn = socket.create_connection(("127.0.0.1", port), timeout=5)
        try:
            conn.sendall(
                b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
                b"Transfer-Encoding: chunked\r\n\r\n"
                b"7\r\nchunked\r\n5\r\n-body\r\n0\r\n\r\n"
            )
            data = b""
            while True:
                part = conn.recv(65536)
                if not part:
                    break
                data += part
        finally:
            conn.close()
        head, _, payload = data.partition(b"\r\n\r\n")
        ok = head.startswith(b"HTTP/1.1 200") and payload == b"echo:chunked-body"
        results.append(("HTTP chunked request decoding", ok, "" if ok else repr(payload[:80])))

        # Concurrent clients exercise the worker pool and binary-safe handlers.
        import concurrent.futures
        def one(i: int):
            payload = f"client-{i}".encode()
            st, bd = request(port, "POST", "/echo", payload)
            return st.startswith(b"HTTP/1.1 200") and bd == b"echo:" + payload
        with concurrent.futures.ThreadPoolExecutor(max_workers=10) as pool:
            concurrent_ok = all(pool.map(one, range(20)))
        results.append(("HTTP concurrent clients", concurrent_ok, "" if concurrent_ok else "concurrent request failed"))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)

    proc2, port2, err2 = start_server({"NEVAARIZE_HTTP_MAX_BODY_BYTES": "64"})
    if proc2 is None:
        results.append(("HTTP limit server starts", False, err2))
    else:
        try:
            status, _ = request(port2, "POST", "/echo", b"x" * 200)
            ok = status.startswith(b"HTTP/1.1 413")
            results.append(("HTTP body budget rejects oversized request", ok, "" if ok else repr(status)))
        finally:
            proc2.terminate()
            try:
                proc2.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc2.kill()
                proc2.wait(timeout=5)
    return results


def regression_checks():
    results = []
    try:
        res = run([sys.executable, "tests/runner.py", "--bin", str(BINARY),
                   "--suite", "golden", "--suite", "negative", "--suite", "torture"], timeout=120)
        results.append(("golden/negative/torture regression suites", res.returncode == 0,
                        "" if res.returncode == 0 else res.stdout[-400:]))
    except subprocess.TimeoutExpired:
        results.append(("regression suites timeout", False))
    try:
        res = run([sys.executable, "tests/harness/run_tests.py"], timeout=120)
        results.append(("harness protocol/worker/transport suite", res.returncode == 0,
                        "" if res.returncode == 0 else (res.stdout + res.stderr)[-400:]))
    except subprocess.TimeoutExpired:
        results.append(("harness suite timeout", False))

    makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
    results.append(("baseline portable build pinned to x86-64-v2",
                    "BASELINE_ARCH ?= x86-64-v2" in makefile, ""))
    results.append(("stack protector enabled", "-fstack-protector-strong" in makefile, ""))
    results.append(("ThreadSanitizer build target present", "TARGET_TSAN" in makefile and "CXXFLAGS_TSAN" in makefile, ""))

    try:
        res = run([sys.executable, "scripts/check_dependencies.py", "--source-only"], timeout=30)
        results.append(("strict C++ stdlib-only source/manifest/build policy", res.returncode == 0,
                        "" if res.returncode == 0 else (res.stdout + res.stderr)[-400:]))
    except subprocess.TimeoutExpired:
        results.append(("dependency source policy timeout", False))
    try:
        res = run([sys.executable, "tests/policy/test_dependency_guard.py"], timeout=60)
        results.append(("dependency guard behavioral self-tests", res.returncode == 0,
                        "" if res.returncode == 0 else (res.stdout + res.stderr)[-400:]))
    except subprocess.TimeoutExpired:
        results.append(("dependency guard self-tests timeout", False))
    try:
        res = run([sys.executable, "scripts/check_dependencies.py", "--binary", str(BINARY),
                   "--binary-only"], timeout=30)
        results.append(("zero external dynamic library dependencies", res.returncode == 0,
                        "" if res.returncode == 0 else (res.stdout + res.stderr)[-400:]))
    except subprocess.TimeoutExpired:
        results.append(("dynamic dependency check timeout", False))
    return results


def backend_checks():
    results = []
    try:
        res = run([sys.executable, "tests/backend/run_backend_tests.py", "--bin", str(BINARY)], timeout=120)
    except subprocess.TimeoutExpired:
        return [("backend hardening gate", False, "timeout")]
    if res.returncode != 0:
        return [("backend hardening gate", False, (res.stdout + res.stderr)[-400:])]
    pass_lines = [line for line in res.stdout.splitlines() if line.startswith("[PASS] backend: ")]
    if not pass_lines:
        return [("backend hardening gate", False, "no backend checks reported")]
    for line in pass_lines:
        results.append((line[len("[PASS] backend: "):], True, ""))
    return results


def run_category(results):
    passed = sum(1 for r in results if r[1])
    return passed == len(results), passed, len(results)


def main() -> int:
    if not BINARY.exists():
        print(f"[FAIL] binary missing: {BINARY}")
        return 1
    categories = [
        ("semantics-and-differential-oracle", 25, semantic_checks),
        ("resource-policy-and-oom-safety", 10, resource_checks),
        ("universality-witnesses", 10, universality_checks),
        ("http-hardening-and-concurrency", 15, http_checks),
        ("regression-and-portability", 20, regression_checks),
        ("backend-hardening-and-operations", 20, backend_checks),
    ]
    earned = 0
    total_weight = sum(weight for _, weight, _ in categories)
    all_ok = True
    for name, weight, fn in categories:
        raw = fn()
        norm = []
        for item in raw:
            if len(item) == 2:
                norm.append((item[0], item[1], ""))
            else:
                norm.append(item)
        ok, passed, count = run_category(norm)
        ratio = (passed / count) if count else 0.0
        earned += int(weight * ratio)
        label = "PASS" if ok else "FAIL"
        print(f"[{label}] {name}: {passed}/{count} checks ({int(weight * ratio)}/{weight})")
        for check_name, check_ok, detail in norm:
            if not check_ok:
                print(f"       [x] {check_name}: {detail}")
        all_ok = all_ok and ok
    score = 100 if all_ok else int(earned * 100 / total_weight)
    print("================================================================================")
    print(f"Adequacy rate: {score}/100")
    return 0 if score == 100 else 1


if __name__ == "__main__":
    sys.exit(main())
