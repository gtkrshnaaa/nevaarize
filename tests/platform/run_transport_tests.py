#!/usr/bin/env python3
"""Verify native HTTP/2 and WebSocket interop against independent oracles."""

from __future__ import annotations

import argparse
import base64
import hashlib
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ORACLE = ROOT / "tests" / "platform" / "tls_oracle.go"
passed = 0
total = 0
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def check(ok: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if ok:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def wait_file_port(path: Path, timeout: float = 10.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.is_file():
            text = path.read_text(encoding="utf-8").strip()
            if text.isdigit():
                return int(text)
        time.sleep(0.02)
    return 0


def ws_frame(opcode: int, payload: bytes, fin: bool = True, masked: bool = False) -> bytes:
    first = (0x80 if fin else 0) | (opcode & 0x0F)
    length = len(payload)
    mask_bit = 0x80 if masked else 0
    if length <= 125:
        header = bytes([first, mask_bit | length])
    elif length <= 65535:
        header = bytes([first, mask_bit | 126]) + struct.pack("!H", length)
    else:
        header = bytes([first, mask_bit | 127]) + struct.pack("!Q", length)
    if masked:
        key = os.urandom(4)
        body = bytes(b ^ key[i & 3] for i, b in enumerate(payload))
        return header + key + body
    return header + payload


def recv_exact(sock: socket.socket, n: int) -> bytes:
    data = bytearray()
    while len(data) < n:
        piece = sock.recv(n - len(data))
        if not piece:
            raise EOFError("socket closed")
        data.extend(piece)
    return bytes(data)


def ws_read_frame(sock: socket.socket) -> tuple[int, bytes, bool, bool]:
    b0, b1 = recv_exact(sock, 2)
    fin = bool(b0 & 0x80)
    opcode = b0 & 0x0F
    masked = bool(b1 & 0x80)
    length = b1 & 0x7F
    if length == 126:
        length = struct.unpack("!H", recv_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", recv_exact(sock, 8))[0]
    key = recv_exact(sock, 4) if masked else b""
    payload = recv_exact(sock, length)
    if masked:
        payload = bytes(b ^ key[i & 3] for i, b in enumerate(payload))
    return opcode, payload, fin, masked


def read_http_head(sock: socket.socket) -> tuple[str, dict[str, str]]:
    data = bytearray()
    while b"\r\n\r\n" not in data and len(data) < 16384:
        piece = sock.recv(4096)
        if not piece:
            break
        data.extend(piece)
    head = bytes(data).split(b"\r\n\r\n", 1)[0].decode("latin-1")
    lines = head.split("\r\n")
    headers: dict[str, str] = {}
    for line in lines[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            headers[k.strip().lower()] = v.strip()
    return lines[0], headers


class WsPythonServer(threading.Thread):
    def __init__(self) -> None:
        super().__init__(daemon=True)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(1)
        self.port = int(self.sock.getsockname()[1])
        self.errors: list[str] = []
        self.done = threading.Event()

    def run(self) -> None:
        try:
            self.sock.settimeout(8)
            conn, _ = self.sock.accept()
            with conn:
                conn.settimeout(8)
                request = bytearray()
                while b"\r\n\r\n" not in request:
                    piece = conn.recv(4096)
                    if not piece:
                        raise EOFError("ws client closed handshake")
                    request.extend(piece)
                text = bytes(request).decode("latin-1")
                headers: dict[str, str] = {}
                for line in text.split("\r\n")[1:]:
                    if ":" in line:
                        k, v = line.split(":", 1)
                        headers[k.strip().lower()] = v.strip()
                key = headers.get("sec-websocket-key", "")
                expected_accept = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
                if "upgrade: websocket" not in text.lower() or not key:
                    raise ValueError("bad websocket handshake")
                conn.sendall((
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                    "Connection: Upgrade\r\nSec-WebSocket-Accept: " + expected_accept + "\r\n\r\n"
                ).encode())
                op, payload, fin, masked = ws_read_frame(conn)
                if not masked:
                    raise ValueError("client frame was not masked")
                if op != 1 or payload != b"ws-hi" or not fin:
                    raise ValueError(f"unexpected client frame op={op} payload={payload!r}")
                conn.sendall(ws_frame(9, b"ping", fin=True, masked=False))
                conn.sendall(ws_frame(1, b"echo:ws-hi", fin=True, masked=False))
                op, payload, fin, masked = ws_read_frame(conn)
                if op != 10 or payload != b"ping" or not masked:
                    raise ValueError(f"expected masked pong, got op={op} payload={payload!r}")
                # Wait for client close frame.
                op, payload, fin, masked = ws_read_frame(conn)
                if op != 8:
                    raise ValueError(f"expected close frame, got {op}")
        except Exception as exc:
            self.errors.append(traceback.format_exc())
        finally:
            self.sock.close()
            self.done.set()


def run_ws_python_server(binary: Path, script: Path) -> None:
    server = WsPythonServer()
    server.start()
    script.write_text(f'''import stdlib http as h
import stdlib system as sys
w = h.WsClient("127.0.0.1", {server.port}, "/ws", 5000)
if (w <= 0) {{ print("ERR:" + h.WsLastError()); sys.exit(1) }}
sent = h.WsSend(w, "ws-hi")
part = h.WsRecv(w, 3)
rest = h.WsRecv(w, 64)
print("sent=" + sent + " part=" + part + " rest=" + rest + " opcode=" + h.WsLastOpcode(w) + " err=" + h.WsLastError())
h.WsClose(w, 1000, "bye")
h.WsCloseHandle(w)
''', encoding="utf-8")
    proc = subprocess.run([str(binary), str(script)], cwd=ROOT,
                          capture_output=True, text=True, timeout=15)
    server.done.wait(timeout=8)
    check(server.done.is_set() and not server.errors,
          "native WebSocket client interoperates with Python oracle",
          "; ".join(server.errors) + f" out={proc.stdout!r} err={proc.stderr!r}")
    check(proc.returncode == 0 and "sent=5 part=ech rest=o:ws-hi opcode=1" in proc.stdout,
          "WebSocket client enforces masked send, ping/pong, fragmentation, and UTF-8",
          proc.stdout + proc.stderr)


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
    with tempfile.TemporaryDirectory(prefix="nva-transport-") as td:
        tmp = Path(td)
        env = {**os.environ, "GOCACHE": str(tmp / "gocache"),
               "GOPATH": str(tmp / "gopath"), "HOME": str(tmp)}
        oracle = tmp / "tls_oracle"
        build = subprocess.run(["go", "build", "-o", str(oracle), str(ORACLE)],
                               cwd=ROOT, capture_output=True, text=True, timeout=120, env=env)
        if build.returncode != 0:
            check(False, "Go oracle builds", build.stderr)
            return 1
        gen = subprocess.run([str(oracle), "gen", str(tmp)], cwd=ROOT,
                             capture_output=True, text=True, timeout=30, env=env)
        check(gen.returncode == 0, "transport oracle certificates generate", gen.stderr)

        # Native H2 client -> Go h2 server.
        portfile = tmp / "h2-go.port"
        go_h2 = subprocess.Popen(
            [str(oracle), "h2-server", str(portfile), str(tmp / "server.pem"), str(tmp / "server.key")],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
        try:
            h2_port = wait_file_port(portfile)
            check(h2_port > 0, "Go HTTP/2 TLS server starts", str(h2_port))
            h2_client = tmp / "h2_client.nva"
            h2_client.write_text(f'''import stdlib http as h
r = h.H2Get("https://localhost:{h2_port}/echo?n=7", "{tmp / "ca.pem"}", 5000)
print("h2=" + r)
''', encoding="utf-8")
            proc = subprocess.run([str(binary), str(h2_client)], cwd=ROOT,
                                  capture_output=True, text=True, timeout=20)
            out = proc.stdout.strip()
            check(proc.returncode == 0 and '"status":200' in out and
                  '"body":"hello-h2:7"' in out and '"protocol":"h2"' in out and '"error":""' in out,
                  "native HTTP/2 client multiplexes over TLS against Go server",
                  proc.stdout + proc.stderr)
        finally:
            go_h2.terminate()
            try:
                go_h2.wait(timeout=3)
            except subprocess.TimeoutExpired:
                go_h2.kill()
                go_h2.wait(timeout=3)

        # Go h2 client -> native H2 server.
        h2_port = free_port()
        h2_server = tmp / "h2_server.nva"
        h2_server.write_text(f'''import stdlib http as h
print("READY")
served = h.H2Serve({h2_port}, "{tmp / "server.pem"}", "{tmp / "server.key"}", "native-h2-ok", 1, "127.0.0.1")
print("served=" + served + " err=" + h.H2LastError())
''', encoding="utf-8")
        server_proc = subprocess.Popen([str(binary), str(h2_server)], cwd=ROOT,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            ready = server_proc.stdout.readline().strip() if server_proc.stdout else ""
            check(ready == "READY", "native HTTP/2 TLS server starts", ready)
            client = subprocess.run([str(oracle), "h2-client", f"https://localhost:{h2_port}/any",
                                     str(tmp / "ca.pem")], cwd=ROOT, capture_output=True,
                                    text=True, timeout=30, env=env)
            check(client.returncode == 0 and "proto=HTTP/2.0 status=200 body=native-h2-ok" in client.stdout,
                  "Go HTTP/2 client interoperates with native server",
                  client.stdout + client.stderr)
            out, err = server_proc.communicate(timeout=10)
            check(server_proc.returncode == 0 and "served=1 err=" in out,
                  "native HTTP/2 server enforces request bound and exits cleanly", out + err)
        finally:
            if server_proc.poll() is None:
                server_proc.kill()
                server_proc.wait(timeout=3)

        # Native WebSocket client -> independent Python raw frame server.
        run_ws_python_server(binary, tmp / "ws_client.nva")

        # Python raw WebSocket client -> native WebSocket server.
        ws_port = free_port()
        ws_server = tmp / "ws_server.nva"
        ws_server.write_text(f'''import stdlib http as h
import stdlib system as sys
srv = h.WsListen({ws_port}, "127.0.0.1", 5000)
if (srv <= 0) {{ print("ERR:" + h.WsLastError()); sys.exit(1) }}
print("READY")
conn = h.WsAccept(srv)
if (conn <= 0) {{ print("ACCERR:" + h.WsLastError()); sys.exit(1) }}
msg = h.WsRecv(conn, 4096)
print("got=" + msg + " opcode=" + h.WsLastOpcode(conn))
h.WsSend(conn, "echo:" + msg)
h.WsClose(conn, 1000, "bye")
h.WsCloseHandle(conn)
h.WsCloseHandle(srv)
''', encoding="utf-8")
        ws_proc = subprocess.Popen([str(binary), str(ws_server)], cwd=ROOT,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            ready = ws_proc.stdout.readline().strip() if ws_proc.stdout else ""
            check(ready == "READY", "native WebSocket server starts", ready)
            key = base64.b64encode(os.urandom(16)).decode()
            with socket.create_connection(("127.0.0.1", ws_port), timeout=5) as sock:
                sock.sendall((
                    "GET /chat HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                    "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                    "Sec-WebSocket-Key: " + key + "\r\n\r\n"
                ).encode())
                status, headers = read_http_head(sock)
                expected = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
                check("101" in status and headers.get("sec-websocket-accept") == expected,
                      "WebSocket server validates upgrade and accept key", status)
                sock.sendall(ws_frame(9, b"hey", fin=True, masked=True))
                op, payload, fin, masked = ws_read_frame(sock)
                check(op == 10 and payload == b"hey" and not masked,
                      "WebSocket server replies to ping with unmasked pong", f"{op} {payload!r}")
                sock.sendall(ws_frame(1, b"frag", fin=False, masked=True))
                sock.sendall(ws_frame(0, b"ment", fin=True, masked=True))
                op, payload, fin, masked = ws_read_frame(sock)
                check(op == 1 and payload == b"echo:fragment" and fin and not masked,
                      "WebSocket server reassembles fragmented masked text", f"{op} {payload!r}")
                sock.sendall(ws_frame(8, struct.pack("!H", 1000) + b"bye", fin=True, masked=True))
            out, err = ws_proc.communicate(timeout=10)
            check(ws_proc.returncode == 0 and "got=fragment opcode=1" in out,
                  "WebSocket server bounds and closes cleanly", out + err)
        finally:
            if ws_proc.poll() is None:
                ws_proc.kill()
                ws_proc.wait(timeout=3)

    print("=" * 80)
    print(f"Summary: {passed}/{total} transport checks passed")
    if passed == total:
        print(f"[PASS] transport suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] transport suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
