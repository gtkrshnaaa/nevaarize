#!/usr/bin/env python3
"""Verify native TLS 1.3 interop and X.509 validation against a Go oracle."""

from __future__ import annotations

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ORACLE = ROOT / "tests" / "platform" / "tls_oracle.go"
passed = 0
total = 0


def check(ok: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if ok:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def run(cmd: list[str], timeout: int = 30, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    merged = dict(os.environ)
    if env:
        merged.update(env)
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout, env=merged)


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def wait_port(path: Path, timeout: float = 10.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.is_file():
            text = path.read_text(encoding="utf-8").strip()
            if text.isdigit():
                return int(text)
        time.sleep(0.02)
    return 0


def go_cache_env(tmp: Path) -> dict[str, str]:
    return {"GOCACHE": str(tmp / "go-cache"), "GOPATH": str(tmp / "gopath"), "HOME": str(tmp)}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1
    with tempfile.TemporaryDirectory(prefix="nva-tls-") as td:
        tmp = Path(td)
        oracle = tmp / "tls_oracle"
        env = {**os.environ, **go_cache_env(tmp)}
        build = run(["go", "build", "-o", str(oracle), str(ORACLE)], timeout=120, env=env)
        if build.returncode != 0:
            check(False, "Go oracle builds", build.stdout + build.stderr)
            return 1
        gen = run([str(oracle), "gen", str(tmp)], timeout=30, env=env)
        check(gen.returncode == 0 and (tmp / "ca.pem").is_file() and (tmp / "server.key").is_file(),
              "Go oracle generates CA and server certificate chain", gen.stdout + gen.stderr)

        # Our TLS client -> Go TLS 1.3 server.
        portfile = tmp / "go-server.port"
        server = subprocess.Popen(
            [str(oracle), "tls-server", str(portfile), str(tmp / "server.pem"), str(tmp / "server.key")],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            env=env)
        try:
            go_port = wait_port(portfile)
            check(go_port > 0, "Go TLS 1.3 oracle server starts", str(go_port))
            client_script = tmp / "tls_client.nva"
            client_script.write_text(f'''import stdlib http as h
import stdlib system as sys
ch = h.TlsConnect("127.0.0.1", {go_port}, "{tmp / "ca.pem"}", "localhost", "")
if (ch <= 0) {{
    print("ERR:" + h.TlsLastError())
    sys.exit(1)
}}
written = h.TlsWrite(ch, "hello-tls\\n")
reply = h.TlsRead(ch, 4096)
print("written=" + written + " reply=" + reply)
h.TlsClose(ch)
''', encoding="utf-8")
            proc = run([str(binary), str(client_script)], timeout=20)
            bad_script = tmp / "tls_bad_host.nva"
            bad_script.write_text(f'''import stdlib http as h
import stdlib sys as sys
ch = h.TlsConnect("127.0.0.1", {go_port}, "{tmp / "ca.pem"}", "wrong.example", "")
print("bad_handle=" + ch)
if (ch <= 0) {{ print("bad_error=" + h.TlsLastError()) }} else {{ h.TlsClose(ch) }}
'''.replace("import stdlib sys as sys\n", ""), encoding="utf-8")
            bad = run([str(binary), str(bad_script)], timeout=20)
        finally:
            server.terminate()
            try:
                _, server_err = server.communicate(timeout=3)
            except subprocess.TimeoutExpired:
                server.kill()
                _, server_err = server.communicate(timeout=3)
        check(proc.returncode == 0 and "written=10 reply=ECHO:hello-tls" in proc.stdout,
              "native TLS 1.3 client interoperates with Go server",
              proc.stdout + proc.stderr + " go_err=" + server_err)
        check("bad_handle=-1" in bad.stdout and "bad_error=" in bad.stdout and
              "certificate verification failed" in bad.stdout,
              "TLS client rejects hostname mismatch", bad.stdout + bad.stderr)

        # Go TLS 1.3 client -> our TLS server.
        port = free_port()
        server_script = tmp / "tls_server.nva"
        server_script.write_text(f'''import stdlib http as h
import stdlib system as sys
srv = h.TlsListen({port}, "{tmp / "server.pem"}", "{tmp / "server.key"}", "", "127.0.0.1")
if (srv <= 0) {{
    print("ERR:" + h.TlsLastError())
    sys.exit(1)
}}
print("READY")
conn = h.TlsAccept(srv)
if (conn <= 0) {{
    print("ACCERR:" + h.TlsLastError())
    sys.exit(1)
}}
data = h.TlsRead(conn, 4096)
print("got=" + data)
h.TlsWrite(conn, "ECHO:" + data)
h.TlsClose(conn)
h.TlsClose(srv)
''', encoding="utf-8")
        our_server = subprocess.Popen([str(binary), str(server_script)], cwd=ROOT,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            ready = our_server.stdout.readline().strip() if our_server.stdout else ""
            check(ready == "READY", "native TLS 1.3 server starts", ready)
            client = run([str(oracle), "tls-client", f"127.0.0.1:{port}",
                          str(tmp / "ca.pem"), "localhost", "hello-go\n"], timeout=30, env=env)
            check(client.returncode == 0 and "version=304" in client.stdout and
                  "reply=ECHO:hello-go" in client.stdout,
                  "Go TLS 1.3 client interoperates with native server",
                  client.stdout + client.stderr)
            out, err = our_server.communicate(timeout=10)
            check(our_server.returncode == 0 and "got=hello-go" in out,
                  "native TLS server receives and closes cleanly", out + err)
        finally:
            if our_server.poll() is None:
                our_server.kill()
                our_server.wait(timeout=3)

    print("=" * 80)
    print(f"Summary: {passed}/{total} TLS checks passed")
    if passed == total:
        print(f"[PASS] TLS suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] TLS suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
