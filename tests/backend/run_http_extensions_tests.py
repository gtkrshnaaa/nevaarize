#!/usr/bin/env python3
"""Verify HTTP streaming, Unix listener, path params, middleware, cookie, and multipart APIs."""

from __future__ import annotations

import argparse
import json
import os
import select
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).resolve().parent / "fixtures"
UNIX_SOCKET = "/tmp/nevaarize-http-extensions.sock"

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


def start_service(binary: Path, script: str, marker: str) -> tuple[subprocess.Popen[str], str]:
    proc = subprocess.Popen(
        [str(binary), str(FIXTURES / script)],
        cwd=ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    ready, _, _ = select.select([proc.stdout], [], [], 10)
    if not ready:
        proc.kill()
        out, err = proc.communicate(timeout=5)
        return proc, f"no start line: out={out[-300:]} err={err[-500:]}"
    line = proc.stdout.readline().strip() if proc.stdout else ""
    if not line.startswith(marker):
        proc.kill()
        out, err = proc.communicate(timeout=5)
        return proc, f"bad start line {line!r}: out={out[-300:]} err={err[-500:]}"
    return proc, ""


def stop_service(proc: subprocess.Popen[str]) -> tuple[int, str]:
    proc.terminate()
    try:
        out, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate(timeout=5)
    return proc.returncode, out + err


def http_call(port: int, method: str, path: str, headers: dict[str, str] | None = None,
              body: bytes | None = None) -> tuple[int, dict[str, str], bytes]:
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=body,
                                     headers=headers or {}, method=method)
    try:
        with urllib.request.urlopen(request, timeout=5) as response:
            return response.status, {k.lower(): v for k, v in response.headers.items()}, response.read()
    except urllib.error.HTTPError as error:
        return error.code, {k.lower(): v for k, v in error.headers.items()}, error.read()


def raw_socket_request(port: int, path: str) -> socket.socket:
    sock = socket.create_connection(("127.0.0.1", port), timeout=5)
    sock.sendall((f"GET {path} HTTP/1.1\r\nHost: localhost\r\nX-Token: ok\r\n\r\n").encode("utf-8"))
    return sock


def main() -> int:
    parser = argparse.ArgumentParser(description="Run HTTP extension tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    proc = subprocess.Popen(
        [str(binary), str(FIXTURES / "http_extensions_service.nva")],
        cwd=ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    ready, _, _ = select.select([proc.stdout], [], [], 10)
    line = proc.stdout.readline().strip() if ready and proc.stdout else ""
    try:
        port = int(line)
    except ValueError:
        proc.kill()
        out, err = proc.communicate(timeout=5)
        check(False, "HTTP extensions service starts", f"line={line!r} out={out[-300:]} err={err[-500:]}")
        return 1
    check(port > 0, "HTTP extensions service starts")

    try:
        status, _, body = http_call(port, "GET", "/params/42")
        check(status == 401 and body == b"denied", "middleware short-circuits without token",
              f"status={status} body={body!r}")

        status, headers, body = http_call(port, "GET", "/params/42", {"X-Token": "ok"})
        parsed = json.loads(body.decode("utf-8")) if body else {}
        check(status == 200 and parsed.get("id") == "42" and parsed.get("path") == "/params/42",
              "path parameter route populates params map", f"status={status} body={body!r}")

        sock = raw_socket_request(port, "/stream")
        sock.settimeout(5)
        raw_header = b""
        while b"\r\n\r\n" not in raw_header:
            piece = sock.recv(4096)
            if not piece:
                break
            raw_header += piece
        header_bytes, _, first = raw_header.partition(b"\r\n\r\n")
        header_bytes += b"\r\n\r\n"
        first_deadline = time.monotonic() + 0.7
        while time.monotonic() < first_deadline and b"first\n" not in first:
            remaining = max(0.001, first_deadline - time.monotonic())
            sock.settimeout(remaining)
            try:
                piece = sock.recv(4096)
            except socket.timeout:
                break
            if not piece:
                break
            first += piece
            if b"first\n" in first:
                break
        second = b""
        second_deadline = time.monotonic() + 2.5
        while time.monotonic() < second_deadline and b"0\r\n\r\n" not in second:
            sock.settimeout(max(0.01, second_deadline - time.monotonic()))
            try:
                piece = sock.recv(8192)
            except socket.timeout:
                break
            if not piece:
                break
            second += piece
        remainder = b""
        sock.close()
        combined = header_bytes + first + second + remainder
        check(b"first\n" in first and b"second" not in first and b"second" in second + remainder,
              "streaming chunks arrive incrementally before completion",
              f"header={header_bytes[:120]!r} first={first[:200]!r} second={second[:200]!r}")
        check(b"Transfer-Encoding: chunked" in combined and b"first\n" in combined,
              "streaming response uses chunked framing", combined[:400].decode("latin-1"))
        check(b"event: tick\nid: 1\ndata: second\n\n" in combined,
              "streaming SSE event formats fields", combined[-300:].decode("latin-1"))
        check(b"0\r\n\r\n" in combined, "streaming response terminates with final chunk")

        status, headers, body = http_call(port, "GET", "/cookie",
                                          {"X-Token": "ok", "Cookie": "session=xyz; theme=dark"})
        set_cookie = headers.get("set-cookie", "")
        check(status == 200 and body == b"cookie=xyz" and "session=abc123" in set_cookie
              and "Path=/" in set_cookie and "HttpOnly" in set_cookie and "SameSite=Lax" in set_cookie,
              "cookie parser and serializer round-trip attributes",
              f"status={status} body={body!r} set-cookie={set_cookie!r}")

        boundary = "----nevaarizeBoundary7MA4YWxk"
        multipart = (
            f"--{boundary}\r\n"
            'Content-Disposition: form-data; name="field"; filename="sample.txt"\r\n'
            "Content-Type: text/plain\r\n\r\n"
            "payload-123\r\n"
            f"--{boundary}--\r\n"
        ).encode("utf-8")
        status, _, body = http_call(
            port, "POST", "/multipart",
            {"X-Token": "ok", "Content-Type": f"multipart/form-data; boundary={boundary}"},
            multipart,
        )
        check(status == 200 and body == b"field:sample.txt:payload-123",
              "multipart parser returns bounded part fields", f"status={status} body={body!r}")

        abort = raw_socket_request(port, "/stream")
        abort.recv(256)
        abort.close()
        time.sleep(0.25)
        status, _, body = http_call(port, "GET", "/params/7", {"X-Token": "ok"})
        check(status == 200 and b'"id":"7"' in body.replace(b" ", b""),
              "client stream abort does not poison server", f"status={status} body={body!r}")

        docs = (ROOT / "docs" / "SECURITY.md").read_text(encoding="utf-8")
        http_doc = (ROOT / "docs" / "stdlib" / "http.md").read_text(encoding="utf-8")
        check(all(token in docs for token in ("HTTP/2", "HTTP/3", "WebSocket", "database", "cache", "queue"))
              and "Unix" in http_doc and "StreamStart" in http_doc and "CookieParse" in http_doc,
              "retained HTTP/sidecar boundaries and extension APIs are documented")
    finally:
        rc, output = stop_service(proc)
    check(rc == 0 and "Core Panic" not in output, "HTTP extensions service shuts down cleanly",
          f"rc={rc} output={output[-300:]}")

    try:
        os.unlink(UNIX_SOCKET)
    except FileNotFoundError:
        pass
    unix_proc, unix_error = start_service(binary, "http_unix_service.nva", "ready")
    check(unix_error == "", "Unix-domain HTTP service starts", unix_error)
    try:
        if unix_error == "":
            deadline = time.monotonic() + 5
            while not os.path.exists(UNIX_SOCKET) and time.monotonic() < deadline:
                time.sleep(0.02)
            client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            client.settimeout(5)
            client.connect(UNIX_SOCKET)
            client.sendall(b"GET /hello HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            response = b""
            while True:
                chunk = client.recv(4096)
                if not chunk:
                    break
                response += chunk
            client.close()
            check(b"200 OK" in response and b"unix-hello" in response,
                  "Unix-domain HTTP listener serves requests", response[:400].decode("latin-1"))
    finally:
        if unix_error == "":
            unix_rc, unix_output = stop_service(unix_proc)
            check(unix_rc == 0, "Unix-domain HTTP service shuts down cleanly",
                  f"rc={unix_rc} output={unix_output[-300:]}")
            check(not os.path.exists(UNIX_SOCKET), "Unix-domain socket file is removed on shutdown")

    print("=" * 80)
    print(f"Summary: {passed}/{total} HTTP extension checks passed")
    if passed == total:
        print(f"[PASS] HTTP extensions suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] HTTP extensions suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
