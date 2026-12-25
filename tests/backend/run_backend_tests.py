#!/usr/bin/env python3
"""Backend readiness gate: HTTP hardening, graceful lifecycle, logs, and metrics."""

from __future__ import annotations

import argparse
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tests" / "backend" / "fixtures" / "backendServer.nva"


def run_script(binary: Path, tmp: Path, name: str, source: str,
               env_extra: dict[str, str] | None = None,
               timeout: int = 15,
               extra_args: list[str] | None = None) -> tuple[int, str, str, float]:
    script = tmp / f"{name}.nva"
    script.write_text(source, encoding="utf-8")
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    command = [str(binary)]
    if extra_args:
        command.extend(extra_args)
    command.append(str(script))
    started = time.monotonic()
    proc = subprocess.run(command, cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=timeout)
    return proc.returncode, proc.stdout.strip(), proc.stderr.strip(), time.monotonic() - started


def start_fixture(binary: Path, env_extra: dict[str, str] | None = None) -> tuple[subprocess.Popen, int, str]:
    env = dict(os.environ)
    env.setdefault("NEVAARIZE_HTTP_BIND_ADDR", "127.0.0.1")
    if env_extra:
        env.update(env_extra)
    proc = subprocess.Popen([str(binary), str(FIXTURE)], cwd=ROOT, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    line = proc.stdout.readline().strip() if proc.stdout else ""
    if not line.isdigit():
        proc.kill()
        proc.wait(timeout=5)
        return proc, -1, f"bad port line {line!r}"
    return proc, int(line), ""


def stop_fixture(proc: subprocess.Popen, expect_shutdown: bool = True) -> tuple[int, str, str]:
    proc.terminate()
    try:
        out, err = proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate(timeout=5)
    return proc.returncode, out, err


def raw_request(port: int, raw: bytes, timeout: float = 3.0) -> tuple[int, dict[str, str], bytes]:
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as conn:
        try:
            conn.sendall(raw)
        except (BrokenPipeError, ConnectionResetError):
            pass
        chunks = []
        while True:
            try:
                data = conn.recv(65536)
            except (socket.timeout, ConnectionResetError):
                break
            if not data:
                break
            chunks.append(data)
    response = b"".join(chunks)
    head, sep, body = response.partition(b"\r\n\r\n")
    if not sep:
        return 0, {}, body
    lines = head.split(b"\r\n")
    status = 0
    if lines and lines[0].startswith(b"HTTP/"):
        parts = lines[0].split(b" ")
        if len(parts) >= 2 and parts[1].isdigit():
            status = int(parts[1])
    headers: dict[str, str] = {}
    for line in lines[1:]:
        if b":" not in line:
            continue
        name, value = line.split(b":", 1)
        headers[name.decode("ascii", "replace").strip().lower()] = value.decode("ascii", "replace").strip()
    return status, headers, body


def http_raw(method: str, path: str, headers: dict[str, str] | None = None,
             body: bytes = b"") -> bytes:
    lines = [f"{method} {path} HTTP/1.1", "Host: 127.0.0.1", "Connection: close"]
    if headers:
        for name, value in headers.items():
            lines.append(f"{name}: {value}")
    if body or method in {"POST", "PUT", "PATCH"}:
        lines.append(f"Content-Length: {len(body)}")
    return ("\r\n".join(lines) + "\r\n\r\n").encode() + body


class OneShotResponseServer(threading.Thread):
    def __init__(self, response: bytes, delay: float = 0.0) -> None:
        super().__init__(daemon=True)
        self.response = response
        self.delay = delay
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.sock.settimeout(0.2)
        self.port = int(self.sock.getsockname()[1])
        self.stop = threading.Event()

    def run(self) -> None:
        while not self.stop.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                conn.settimeout(1.0)
                data = b""
                while b"\r\n\r\n" not in data:
                    part = conn.recv(4096)
                    if not part:
                        break
                    data += part
                if self.delay > 0:
                    time.sleep(self.delay)
                conn.sendall(self.response)
            except OSError:
                pass
            finally:
                conn.close()
            break

    def close(self) -> None:
        self.stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.join(timeout=2)


class ScriptedResponseServer(threading.Thread):
    def __init__(self, responses: list[bytes]) -> None:
        super().__init__(daemon=True)
        self.responses = responses
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.sock.settimeout(0.2)
        self.port = int(self.sock.getsockname()[1])
        self.stop = threading.Event()

    def run(self) -> None:
        for response in self.responses:
            while not self.stop.is_set():
                try:
                    conn, _ = self.sock.accept()
                except socket.timeout:
                    continue
                except OSError:
                    return
                try:
                    conn.settimeout(1.0)
                    data = b""
                    while b"\r\n\r\n" not in data:
                        part = conn.recv(4096)
                        if not part:
                            break
                        data += part
                    conn.sendall(response)
                except OSError:
                    pass
                finally:
                    conn.close()
                break

    def close(self) -> None:
        self.stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize backend readiness gate")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    results: list[tuple[str, bool, str]] = []

    def record(name: str, ok: bool, detail: str = "") -> None:
        results.append((name, ok, detail))

    with tempfile.TemporaryDirectory(prefix="nevaarize-backend-") as tmp_dir:
        tmp = Path(tmp_dir)
        proc, port, err = start_fixture(binary, {"NEVAARIZE_HTTP_BIND_ADDR": "127.0.0.1"})
        if port <= 0:
            print(f"[FAIL] backend fixture start: {err}", file=sys.stderr)
            return 1
        try:
            status, headers, body = raw_request(
                port, http_raw("POST", "/echo?name=hello%20world&extra=1+2",
                               {"X-Client": "client-123"}, b"hello-body"))
            parsed = {}
            try:
                parsed = json.loads(body.decode("utf-8"))
            except Exception:
                pass
            ok = (status == 201 and headers.get("x-service") == "nevaarize" and
                  headers.get("content-type") == "application/json" and
                  parsed.get("method") == "POST" and parsed.get("path") == "/echo" and
                  parsed.get("name") == "hello world" and parsed.get("client") == "client-123" and
                  parsed.get("body") == "hello-body")
            record("request headers, decoded query, and response envelope", ok,
                   "" if ok else f"status={status} headers={headers} body={body[:200]!r}")

            status, headers, body = raw_request(
                port,
                b"POST /echo?name=x HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Client: c\r\n"
                b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                b"7\r\nchunked\r\n5\r\n-body\r\n0\r\n\r\n")
            parsed = {}
            try:
                parsed = json.loads(body.decode("utf-8"))
            except Exception:
                pass
            ok = status == 201 and parsed.get("body") == "chunked-body"
            record("chunked request decoding", ok, "" if ok else f"status={status} body={body[:160]!r}")

            status, headers, body = raw_request(port, http_raw("GET", "/text"))
            ok = status == 200 and headers.get("content-type") == "text/plain" and body == b"plain-ok"
            record("text response helper", ok, "" if ok else f"status={status} body={body[:80]!r}")

            status, headers, body = raw_request(port, http_raw("GET", "/status"))
            ok = status == 204 and headers.get("x-custom") == "empty" and body == b""
            record("custom status and empty body", ok, "" if ok else f"status={status} headers={headers}")

            error_text = b"bad \"quote\" \\ path\nline"
            status, headers, body = raw_request(port, http_raw("POST", "/throw", body=error_text))
            error_value = None
            try:
                error_value = json.loads(body.decode("utf-8")).get("error")
            except Exception:
                pass
            ok = status == 500 and headers.get("content-type") == "application/json" and error_value == error_text.decode()
            record("handler exception JSON escaping", ok,
                   "" if ok else f"status={status} body={body[:160]!r}")

            rejection_cases = [
                ("conflicting content-length and transfer-encoding",
                 b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 4\r\n"
                 b"Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 400),
                ("duplicate conflicting content-length",
                 b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 4\r\n"
                 b"Content-Length: 5\r\n\r\nhello", 400),
                ("unsupported transfer-encoding",
                 b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: gzip\r\n\r\n", 400),
                ("invalid header name",
                 b"GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nBad Header: x\r\n\r\n", 400),
                ("invalid header value control character",
                 b"GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Bad: a\x01b\r\n\r\n", 400),
                ("malformed request line",
                 b"BADREQUEST\r\nHost: 127.0.0.1\r\n\r\n", 400),
            ]
            for name, raw, expected in rejection_cases:
                status, _, _ = raw_request(port, raw)
                record(f"reject {name}", status == expected, "" if status == expected else f"status={status}")

            client_source = f"""import stdlib http as http
import stdlib harness as h
import stdlib system as sys

base = "http://127.0.0.1:{port}"
r = http.Request("POST", base + "/echo?name=q", {{"X-Client": "api", "Content-Type": "text/plain"}}, "hello", 3000)
print("req=" + r["status"] + ":" + r["headers"]["x-service"] + ":" + r["error"])
print("body=" + r["body"])
g = http.Get(base + "/health")
print("get=" + g["status"] + ":" + g["body"])
p = http.Post(base + "/echo?name=p", "payload", "text/plain")
print("post=" + p["status"])
bad = http.Get("https://example.com/")
print("https=" + bad["status"] + ":" + bad["error"])
own = http.Server(0)
http.Route(own, "GET", "/own", "own-body")
ownPort = http.ListenAsync(own)
ownResp = http.Get("http://127.0.0.1:" + ownPort + "/own")
st = http.Stats(own)
print("stats=" + st["completed"] + ":" + st["accepted"] + ":" + st["maxConnections"] + ":" + st["maxHeaderBytes"] + ":" + st["maxBodyBytes"] + ":" + st["readTimeoutMs"])
print("own=" + ownResp["status"] + ":" + ownResp["body"])
print("stopped=" + http.Stop(own))
print("sigtimeout=" + sys.waitSignal(50))
"""
            rc, out, err, elapsed = run_script(binary, tmp, "client-api", client_source)
            lines = out.splitlines()
            req_line = lines[0] if len(lines) > 0 else ""
            body_line = lines[1] if len(lines) > 1 else ""
            get_line = lines[2] if len(lines) > 2 else ""
            post_line = lines[3] if len(lines) > 3 else ""
            https_line = lines[4] if len(lines) > 4 else ""
            stats_line = lines[5] if len(lines) > 5 else ""
            own_line = lines[6] if len(lines) > 6 else ""
            stopped_line = lines[7] if len(lines) > 7 else ""
            sig_line = lines[8] if len(lines) > 8 else ""
            body_ok = False
            if body_line.startswith("body="):
                try:
                    parsed_body = json.loads(body_line[5:])
                    body_ok = parsed_body.get("method") == "POST" and parsed_body.get("name") == "q" and parsed_body.get("body") == "hello"
                except Exception:
                    pass
            ok = (rc == 0 and req_line == "req=201:nevaarize:" and body_ok and
                  get_line == "get=200:ok" and post_line == "post=201" and
                  https_line.startswith("https=0:") and "HTTPS" in https_line and
                  stats_line.startswith("stats=") and own_line == "own=200:own-body" and
                  stopped_line == "stopped=1" and sig_line == "sigtimeout=0")
            record("language HTTP client, request, stats, HTTPS rejection", ok,
                   "" if ok else f"rc={rc} out={out!r} err={err[:200]!r}")

            status, _, body = raw_request(port, http_raw("GET", "/metrics"))
            metrics_ok = status == 200 and b"http_requests_total " in body
            record("Prometheus metric rendering through HTTP route", metrics_ok,
                   "" if metrics_ok else f"status={status} body={body[:160]!r}")
        finally:
            rc, out, err = stop_fixture(proc)
        shutdown_ok = rc == 0 and "shutdown=15:1" in out.splitlines()
        record("graceful SIGTERM shutdown drains HTTP server", shutdown_ok,
               "" if shutdown_ok else f"rc={rc} out={out!r} err={err[:200]!r}")

        log_ok = False
        log_detail = ""
        for line in err.splitlines():
            try:
                entry = json.loads(line)
            except Exception:
                continue
            if (entry.get("level") == "info" and entry.get("message") == "server-ready" and
                    isinstance(entry.get("ts"), int) and
                    entry.get("fields", {}).get("service") == "backend-fixture" and
                    entry.get("fields", {}).get("port") == port):
                log_ok = True
                break
        if not log_ok:
            log_detail = f"stderr={err[:300]!r}"
        record("structured JSON log event on stderr", log_ok, log_detail)

        closed = False
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.settimeout(0.5)
            closed = probe.connect_ex(("127.0.0.1", port)) != 0
        record("listener closed after graceful stop", closed, "" if closed else "port still accepts")

        # Observability stdlib filtering and deterministic metric rendering.
        obs_source = """import stdlib harness as h
print(h.metricAdd("requests_total", 2))
print(h.metricAdd("requests_total", 3))
print(h.metricSet("queue_depth", 7))
print(h.metricGet("requests_total"))
print(h.metricGet("missing_metric"))
print(h.metricSet("bad-name", 1))
h.logEvent("info", "started \\"ok\\"", {"service": "api", "port": 8080})
h.logEvent("debug", "filtered", {"x": 1})
h.logEvent("verbose", "invalid", {})
print(h.metricRender())
print(h.metricReset())
print(h.metricGet("requests_total"))
"""
        rc, out, err, _ = run_script(binary, tmp, "observability", obs_source,
                                     {"NEVAARIZE_LOG_LEVEL": "info"})
        obs_lines = out.splitlines()
        expected_prefix = ["2", "5", "7", "5", "0", "-1", "queue_depth 7", "requests_total 5", ""]
        log_entries = []
        for line in err.splitlines():
            try:
                log_entries.append(json.loads(line))
            except Exception:
                pass
        obs_ok = (rc == 0 and obs_lines[:9] == expected_prefix and
                  "2" in obs_lines[9:] and obs_lines[-1] == "0" and
                  len(log_entries) == 1 and log_entries[0].get("level") == "info" and
                  log_entries[0].get("message") == 'started "ok"' and
                  log_entries[0].get("fields") == {"service": "api", "port": 8080})
        record("log filtering/escaping and deterministic metrics", obs_ok,
               "" if obs_ok else f"rc={rc} out={out!r} err={err[:300]!r}")

        crypto_source = """import stdlib crypto as c
print(c.SHA256Hex("abc"))
print(c.HMACSHA256Hex("Jefe", "what do ya want for nothing?"))
print(c.PBKDF2HMACSHA256Hex("password", "salt", 2, 32))
print(c.HexEncode("hi") + ":" + c.HexDecode("6869"))
print(c.Base64Encode("hello") + ":" + c.Base64Decode("aGVsbG8="))
print(c.ConstantTimeEqual("abc", "abc") + ":" + c.ConstantTimeEqual("abc", "abd"))
r1 = c.RandomBytes(32)
r2 = c.RandomBytes(32)
print(len(r1) + ":" + len(r2) + ":" + c.ConstantTimeEqual(r1, r2))
bad = 0
try { c.HexDecode("nothex") } catch (e) { bad = bad + 1 }
try { c.Base64Decode("bad=") } catch (e) { bad = bad + 1 }
try { c.PBKDF2HMACSHA256Hex("p", "salt", 2000001, 32) } catch (e) { bad = bad + 1 }
try { c.RandomBytes(-1) } catch (e) { bad = bad + 1 }
print("bad=" + bad)
"""
        expected_crypto = "\n".join([
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
            "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43",
            "6869:hi",
            "aGVsbG8=:hello",
            "1:0",
            "32:32:0",
            "bad=4",
        ])
        rc, out, err, _ = run_script(binary, tmp, "crypto-jit", crypto_source)
        rc_eval, out_eval, err_eval, _ = run_script(
            binary, tmp, "crypto-eval", crypto_source, extra_args=["--eval-oracle"])
        crypto_ok = (rc == 0 and rc_eval == 0 and out == expected_crypto and
                     out_eval == expected_crypto)
        record("crypto RFC vectors, random, encodings, and strict errors", crypto_ok,
               "" if crypto_ok else f"rc={rc}/{rc_eval} out={out!r} eval={out_eval!r} err={err[:160]!r}")

        # Client chunked response decoding, timeout handling, and response size limit.
        chunked_server = OneShotResponseServer(
            b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nX-Chunk: yes\r\nConnection: close\r\n\r\n"
            b"5\r\nhello\r\n6\r\n-world\r\n0\r\n\r\n")
        chunked_server.start()
        large_server = OneShotResponseServer(
            b"HTTP/1.1 200 OK\r\nContent-Length: 30\r\nConnection: close\r\n\r\n"
            b"0123456789abcdef0123456789abcdef")
        large_server.start()
        slow_server = OneShotResponseServer(
            b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok", delay=0.8)
        slow_server.start()
        try:
            chunk_source = f"""import stdlib http as http
r = http.Get("http://127.0.0.1:{chunked_server.port}/chunk")
print("chunk=" + r["status"] + ":" + r["body"] + ":" + r["headers"]["x-chunk"])
"""
            rc, out, err, _ = run_script(binary, tmp, "client-chunked", chunk_source)
            record("HTTP client chunked response decoding", rc == 0 and out == "chunk=200:hello-world:yes",
                   "" if (rc == 0 and out == "chunk=200:hello-world:yes") else f"rc={rc} out={out!r} err={err[:160]!r}")

            max_source = f"""import stdlib http as http
r = http.Get("http://127.0.0.1:{large_server.port}/large")
print("max=" + r["status"] + ":" + r["error"])
"""
            rc, out, err, _ = run_script(binary, tmp, "client-max", max_source,
                                         {"NEVAARIZE_HTTP_MAX_RESPONSE_BYTES": "16"})
            ok = rc == 0 and out.startswith("max=0:") and "exceeds" in out
            record("HTTP client response size limit", ok,
                   "" if ok else f"rc={rc} out={out!r} err={err[:160]!r}")

            timeout_source = f"""import stdlib http as http
r = http.Request("GET", "http://127.0.0.1:{slow_server.port}/slow", {{}}, "", 200)
print("timeout=" + r["status"] + ":" + r["error"])
"""
            rc, out, err, elapsed = run_script(binary, tmp, "client-timeout", timeout_source)
            ok = rc == 0 and out.startswith("timeout=0:") and "timed out" in out.lower() and elapsed < 2.0
            record("HTTP client timeout is bounded", ok,
                   "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f} err={err[:160]!r}")
        finally:
            chunked_server.close()
            large_server.close()
            slow_server.close()

        # HTTP client keep-alive reuse, stale connection recovery, and strict framing.
        reuse_source = """import stdlib http as http
import stdlib time as tm

own = http.Server(0)
http.Route(own, "GET", "/ping", "pong")
ownPort = http.ListenAsync(own)
base = "http://127.0.0.1:" + ownPort
ok = 1
i = 0
while (i < 5) {
    r = http.Get(base + "/ping")
    if (r["status"] != 200 or r["body"] != "pong" or r["error"] != "") {
        ok = 0
    }
    i = i + 1
}
stats = http.Stats(own)
waited = 0
while (stats["completed"] < 5 && waited < 200) {
    tm.sleep(1)
    stats = http.Stats(own)
    waited = waited + 1
}
print("reuse=" + stats["accepted"] + ":" + stats["completed"] + ":" + ok)
print("stopped=" + http.Stop(own))
"""
        rc, out, err, _ = run_script(binary, tmp, "client-reuse", reuse_source,
                                     {"NEVAARIZE_HTTP_CLIENT_KEEPALIVE": "1"})
        lines = out.splitlines()
        ok = rc == 0 and len(lines) >= 2 and lines[0] == "reuse=1:5:1" and lines[1] == "stopped=1"
        record("HTTP client keep-alive reuses one connection for sequential requests", ok,
               "" if ok else f"rc={rc} out={out!r} err={err[:160]!r}")

        rc, out, err, _ = run_script(binary, tmp, "client-reuse-off", reuse_source,
                                     {"NEVAARIZE_HTTP_CLIENT_KEEPALIVE": "0"})
        lines = out.splitlines()
        ok = rc == 0 and len(lines) >= 2 and lines[0] == "reuse=5:5:1" and lines[1] == "stopped=1"
        record("HTTP client keep-alive disable uses a new connection per request", ok,
               "" if ok else f"rc={rc} out={out!r} err={err[:160]!r}")

        stale_server = ScriptedResponseServer([
            b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: keep-alive\r\n\r\nfirst",
            b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nsecond",
        ])
        stale_server.start()
        try:
            stale_source = f"""import stdlib http as http
r1 = http.Get("http://127.0.0.1:{stale_server.port}/one")
r2 = http.Get("http://127.0.0.1:{stale_server.port}/two")
print("stale=" + r1["status"] + ":" + r1["body"] + ":" + r2["status"] + ":" + r2["body"] + ":" + r2["error"])
"""
            rc, out, err, _ = run_script(binary, tmp, "client-stale", stale_source,
                                         {"NEVAARIZE_HTTP_CLIENT_KEEPALIVE": "1"})
            ok = rc == 0 and out == "stale=200:first:200:second:"
            record("HTTP client discards stale pooled connections safely", ok,
                   "" if ok else f"rc={rc} out={out!r} err={err[:160]!r}")
        finally:
            stale_server.close()

        framing_cases = [
            ("conflicting transfer-encoding and content-length",
             b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n"
             b"Connection: close\r\n\r\n5\r\nhello\r\n0\r\n\r\n",
             "Conflicting Transfer-Encoding and Content-Length"),
            ("duplicate content-length",
             b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n"
             b"Connection: close\r\n\r\nhello",
             "Duplicate Content-Length"),
            ("unsupported transfer-encoding",
             b"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\nConnection: close\r\n\r\nhello",
             "Unsupported Transfer-Encoding"),
        ]
        framing_failures: list[str] = []
        for index, (label, payload, expected_error) in enumerate(framing_cases):
            server = ScriptedResponseServer([payload])
            server.start()
            try:
                source = f"""import stdlib http as http
r = http.Get("http://127.0.0.1:{server.port}/bad")
print("framing=" + r["status"] + ":" + r["error"])
"""
                rc, out, err, _ = run_script(binary, tmp, f"client-framing-{index}", source,
                                             {"NEVAARIZE_HTTP_CLIENT_KEEPALIVE": "1"})
                ok = rc == 0 and out.startswith("framing=0:") and expected_error in out
                if not ok:
                    framing_failures.append(f"{label}: rc={rc} out={out!r} err={err[:120]!r}")
            finally:
                server.close()
        record("HTTP client rejects conflicting response framing", not framing_failures,
               "; ".join(framing_failures[:2]))

        malformed_cases = [
            ("malformed status", b"NOTHTTP 200 OK\r\nContent-Length: 0\r\n\r\n",
             "Malformed HTTP response status line"),
            ("malformed header", b"HTTP/1.1 200 OK\r\nBadHeader\r\nContent-Length: 0\r\n\r\n",
             "Malformed HTTP response header"),
            ("truncated body",
             b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhi",
             "Truncated HTTP response body"),
            ("trailing bytes",
             b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nokEXTRA",
             "Unexpected trailing bytes"),
        ]
        malformed_failures: list[str] = []
        for index, (label, payload, expected_error) in enumerate(malformed_cases):
            server = ScriptedResponseServer([payload])
            server.start()
            try:
                source = f"""import stdlib http as http
r = http.Get("http://127.0.0.1:{server.port}/bad")
print("malformed=" + r["status"] + ":" + r["error"])
"""
                rc, out, err, _ = run_script(binary, tmp, f"client-malformed-{index}", source,
                                             {"NEVAARIZE_HTTP_CLIENT_KEEPALIVE": "1"})
                ok = rc == 0 and out.startswith("malformed=0:") and expected_error in out
                if not ok:
                    malformed_failures.append(f"{label}: rc={rc} out={out!r} err={err[:120]!r}")
            finally:
                server.close()
        record("HTTP client rejects malformed and truncated responses", not malformed_failures,
               "; ".join(malformed_failures[:2]))

        header_server = ScriptedResponseServer([
            b"HTTP/1.1 200 OK\r\nX-Long: " + b"a" * 200 +
            b"\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok",
        ])
        header_server.start()
        try:
            header_source = f"""import stdlib http as http
r = http.Get("http://127.0.0.1:{header_server.port}/headers")
print("header=" + r["status"] + ":" + r["error"])
"""
            rc, out, err, _ = run_script(binary, tmp, "client-header-limit", header_source,
                                         {"NEVAARIZE_HTTP_MAX_HEADER_BYTES": "64"})
            ok = rc == 0 and out.startswith("header=0:") and "headers exceed" in out
            record("HTTP client enforces response header size limit", ok,
                   "" if ok else f"rc={rc} out={out!r} err={err[:160]!r}")
        finally:
            header_server.close()

        # Limits, slow-client timeout, and connection overload protection.
        limit_proc, limit_port, limit_err = start_fixture(binary, {
            "NEVAARIZE_HTTP_BIND_ADDR": "127.0.0.1",
            "NEVAARIZE_HTTP_MAX_HEADER_BYTES": "128",
            "NEVAARIZE_HTTP_MAX_BODY_BYTES": "64",
            "NEVAARIZE_HTTP_READ_TIMEOUT_MS": "800",
            "NEVAARIZE_HTTP_WRITE_TIMEOUT_MS": "1000",
            "NEVAARIZE_HTTP_MAX_CONNECTIONS": "1",
        })
        if limit_port <= 0:
            record("limit fixture start", False, limit_err)
        else:
            try:
                big_header = http_raw("GET", "/health", {"X-Large": "a" * 300})
                status, _, _ = raw_request(limit_port, big_header)
                record("oversized request header rejected with 431", status == 431,
                       "" if status == 431 else f"status={status}")

                status, _, _ = raw_request(limit_port, http_raw("POST", "/echo", body=b"x" * 200))
                record("oversized request body rejected with 413", status == 413,
                       "" if status == 413 else f"status={status}")

                holder = socket.create_connection(("127.0.0.1", limit_port), timeout=3)
                try:
                    holder.sendall(b"GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n")
                    status = 0
                    overload_deadline = time.monotonic() + 0.6
                    while time.monotonic() < overload_deadline:
                        status, _, _ = raw_request(limit_port, http_raw("GET", "/health"), timeout=1.0)
                        if status == 503:
                            break
                        time.sleep(0.02)
                    record("max connections overload rejected with 503", status == 503,
                           "" if status == 503 else f"status={status}")
                finally:
                    holder.close()
                release_deadline = time.monotonic() + 1.0
                while time.monotonic() < release_deadline:
                    status, _, _ = raw_request(limit_port, http_raw("GET", "/health"), timeout=1.0)
                    if status == 200:
                        break
                    time.sleep(0.02)

                slow_start = time.monotonic()
                with socket.create_connection(("127.0.0.1", limit_port), timeout=3) as conn:
                    conn.sendall(b"GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n")
                    chunks = []
                    while True:
                        part = conn.recv(4096)
                        if not part:
                            break
                        chunks.append(part)
                elapsed = time.monotonic() - slow_start
                response = b"".join(chunks)
                ok = response.startswith(b"HTTP/1.1 408") and 0.6 <= elapsed < 2.5
                record("slow client read deadline closes with 408", ok,
                       "" if ok else f"elapsed={elapsed:.2f} response={response[:120]!r}")
            finally:
                rc, out, err = stop_fixture(limit_proc)
            shutdown_ok = rc == 0 and "shutdown=15:1" in out.splitlines()
            record("limit fixture graceful shutdown", shutdown_ok,
                   "" if shutdown_ok else f"rc={rc} out={out!r} err={err[:160]!r}")

    failed = [item for item in results if not item[1]]
    for name, ok, detail in results:
        print(f"[{'PASS' if ok else 'FAIL'}] backend: {name}" + (f" ({detail})" if detail else ""))
    if failed:
        return 1
    print(f"[PASS] backend gate: {len(results)}/{len(results)} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
