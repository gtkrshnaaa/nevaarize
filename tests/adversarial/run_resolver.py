#!/usr/bin/env python3
"""Exercise Nevaarize's dependency-free resolver through net and http surfaces."""

from __future__ import annotations

import argparse
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


class TcpEchoServer(threading.Thread):
    def __init__(self) -> None:
        super().__init__(daemon=True)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.sock.settimeout(0.2)
        self.port = int(self.sock.getsockname()[1])
        self.stop = threading.Event()
        self.accepted = 0

    def run(self) -> None:
        while not self.stop.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            self.accepted += 1
            try:
                conn.settimeout(1.0)
                data = conn.recv(64)
                if data:
                    conn.sendall(b"pong")
            except OSError:
                pass
            finally:
                conn.close()

    def close(self) -> None:
        self.stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.join(timeout=2)


class DnsServer(threading.Thread):
    def __init__(self) -> None:
        super().__init__(daemon=True)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.2)
        self.port = int(self.sock.getsockname()[1])
        self.stop = threading.Event()
        self.queries = 0

    @staticmethod
    def decode_question(packet: bytes) -> tuple[str, int, int]:
        offset = 12
        labels: list[str] = []
        while offset < len(packet) and packet[offset] != 0:
            length = packet[offset]
            offset += 1
            labels.append(packet[offset:offset + length].decode("ascii", "replace").lower())
            offset += length
        offset += 1
        qtype = struct.unpack("!H", packet[offset:offset + 2])[0]
        return ".".join(labels), qtype, offset + 4

    def handle(self, packet: bytes) -> bytes:
        self.queries += 1
        if len(packet) < 12:
            return b""
        txid = packet[:2]
        name, qtype, question_end = self.decode_question(packet)
        question = packet[12:question_end]
        if name == "missing.invalid":
            flags = 0x8183
            answers = b""
            ancount = 0
        elif name == "neva.test" and qtype == 1:
            flags = 0x8180
            answers = (b"\xc0\x0c" + struct.pack("!HHIH", 1, 1, 60, 4) +
                       socket.inet_aton("127.0.0.1"))
            ancount = 1
        else:
            flags = 0x8180
            answers = b""
            ancount = 0
        header = txid + struct.pack("!HHHHH", flags, 1, ancount, 0, 0)
        return header + question + answers

    def run(self) -> None:
        while not self.stop.is_set():
            try:
                packet, addr = self.sock.recvfrom(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            response = self.handle(packet)
            if response:
                self.sock.sendto(response, addr)

    def close(self) -> None:
        self.stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.join(timeout=2)


def run_script(binary: Path, directory: Path, name: str, source: str,
               env_extra: dict[str, str], timeout: int = 20) -> tuple[int, str, str]:
    script = directory / f"{name}.nva"
    script.write_text(source, encoding="utf-8")
    env = os.environ.copy()
    env.update(env_extra)
    try:
        proc = subprocess.run([str(binary), str(script)], cwd=ROOT, env=env,
                              capture_output=True, text=True, timeout=timeout)
        return proc.returncode, proc.stdout.strip(), proc.stderr.strip()
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def connect_script(host: str, port: int) -> str:
    return f"""import stdlib net as net
client = net.tcpConnect("{host}", {port})
ok = 0
if (client > 0) {{
    if (net.send(client, "ping") == 4) {{
        if (net.recv(client, 4) == "pong") {{
            ok = 1
        }}
    }}
    net.close(client)
}}
if (ok == 1) {{
    print("ok=1")
}} else {{
    print("ok=0")
}}
"""


def main() -> int:
    parser = argparse.ArgumentParser(description="Resolver integration tests")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    results: list[tuple[str, bool, str]] = []
    with tempfile.TemporaryDirectory(prefix="nevaarize-resolver-") as tmp_dir:
        tmp = Path(tmp_dir)
        echo = TcpEchoServer()
        echo.start()
        dns = DnsServer()
        dns.start()
        empty_hosts = tmp / "empty.hosts"
        empty_hosts.write_text("", encoding="utf-8")
        hosts = tmp / "hosts"
        hosts.write_text("127.0.0.1 Neva.Hosts.Test alias.test # comment\n", encoding="utf-8")
        resolv = tmp / "resolv.conf"
        resolv.write_text(f"nameserver 127.0.0.1\n", encoding="utf-8")

        def check(name: str, source: str, env_extra: dict[str, str], expected: str) -> None:
            rc, out, err = run_script(binary, tmp, name.replace(" ", "-"), source, env_extra)
            ok = rc == 0 and out == expected
            detail = "" if ok else f"rc={rc} out={out!r} err={err[:200]!r}"
            results.append((name, ok, detail))

        try:
            check("numeric ipv4",
                  connect_script("127.0.0.1", echo.port),
                  {"NEVAARIZE_HOSTS_FILE": str(empty_hosts)}, "ok=1")
            check("hosts file case and trailing dot",
                  connect_script("neva.hosts.test.", echo.port),
                  {"NEVAARIZE_HOSTS_FILE": str(hosts)}, "ok=1")
            check("dns udp A lookup",
                  connect_script("neva.test", echo.port),
                  {"NEVAARIZE_HOSTS_FILE": str(empty_hosts),
                   "NEVAARIZE_RESOLV_CONF": str(resolv),
                   "NEVAARIZE_DNS_PORT": str(dns.port),
                   "NEVAARIZE_DNS_TIMEOUT_MS": "1000"}, "ok=1")
            results.append(("dns query observed", dns.queries > 0, f"queries={dns.queries}"))

            async_source = f"""import stdlib net as net
async function connectOne(port) {{
    client = net.tcpConnect("neva.test", port)
    ok = 0
    if (client > 0) {{
        if (net.send(client, "ping") == 4) {{
            if (net.recv(client, 4) == "pong") {{
                ok = 1
            }}
        }}
        net.close(client)
    }}
    return ok
}}
t1 = connectOne({echo.port})
t2 = connectOne({echo.port})
t3 = connectOne({echo.port})
t4 = connectOne({echo.port})
r1 = await t1
r2 = await t2
r3 = await t3
r4 = await t4
total = r1 + r2 + r3 + r4
if (total == 4) {{
    print("ok=4")
}} else {{
    print("ok=" + total)
}}
"""
            before_async = dns.queries
            check("async concurrent dns lookups", async_source,
                  {"NEVAARIZE_HOSTS_FILE": str(empty_hosts),
                   "NEVAARIZE_RESOLV_CONF": str(resolv),
                   "NEVAARIZE_DNS_PORT": str(dns.port),
                   "NEVAARIZE_DNS_TIMEOUT_MS": "1000"}, "ok=4")
            results.append(("async dns queries observed", dns.queries >= before_async + 4,
                            f"delta={dns.queries - before_async}"))

            nx_source = """import stdlib net as net
client = net.tcpConnect("missing.invalid", 9)
if (client <= 0) {
    print("negative-ok")
} else {
    net.close(client)
    print("negative-fail")
}
"""
            start = time.monotonic()
            rc, out, err = run_script(binary, tmp, "nxdomain", nx_source, {
                "NEVAARIZE_HOSTS_FILE": str(empty_hosts),
                "NEVAARIZE_RESOLV_CONF": str(resolv),
                "NEVAARIZE_DNS_PORT": str(dns.port),
                "NEVAARIZE_DNS_TIMEOUT_MS": "1000",
            })
            elapsed = time.monotonic() - start
            ok = rc == 0 and out == "negative-ok" and elapsed < 5.0
            results.append(("dns nxdomain fails cleanly", ok,
                            "" if ok else f"rc={rc} out={out!r} elapsed={elapsed:.2f} err={err[:160]!r}"))

            localhost_source = """import stdlib http as http
function handleHello(req) {
    return "localhost-ok"
}
srv = http.Server(0)
http.Route(srv, "GET", "/hello", handleHello)
port = http.ListenAsync(srv)
resp = http.Get("http://localhost:" + port + "/hello")
stopped = http.Stop(srv)
print("status=" + resp["status"] + " body=" + resp["body"])
"""
            check("http localhost resolution", localhost_source,
                  {"NEVAARIZE_HOSTS_FILE": str(empty_hosts)}, "status=200 body=localhost-ok")
        finally:
            echo.close()
            dns.close()

    failed = [item for item in results if not item[1]]
    for name, ok, detail in results:
        print(f"[{'PASS' if ok else 'FAIL'}] resolver: {name}" + (f" ({detail})" if detail else ""))
    if failed:
        return 1
    print(f"[PASS] resolver tests: {len(results)}/{len(results)} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
