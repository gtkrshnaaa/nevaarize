#!/usr/bin/env python3
"""Comparative HTTP backend benchmark for Nevaarize and reference languages."""

from __future__ import annotations

import argparse
import json
import os
import socket
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tests" / "backend" / "fixtures" / "httpBenchServer.nva"
LOADGEN_SOURCE = ROOT / "tests" / "backend" / "loadgen.cpp"
REFERENCES = ROOT / "tests" / "backend" / "reference"


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def wait_port(port: int, process: subprocess.Popen, timeout: float = 5.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"server exited early with code {process.returncode}")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.02)
    raise RuntimeError(f"server did not become ready on port {port}")


def peak_rss_kb(pid: int) -> int:
    try:
        with open(f"/proc/{pid}/status", encoding="utf-8") as handle:
            for line in handle:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return 0


def stop_process(process: subprocess.Popen) -> None:
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=3)


def build_tools(tmp: Path, binary: Path) -> dict[str, Path]:
    loadgen = tmp / "loadgen"
    subprocess.run(
        ["g++", "-O2", "-std=c++17", "-pthread", str(LOADGEN_SOURCE), "-o", str(loadgen)],
        check=True, capture_output=True, text=True)
    go_bin = tmp / "http_bench_go"
    subprocess.run(
        ["go", "build", "-o", str(go_bin), str(REFERENCES / "http_bench_go.go")],
        check=True, capture_output=True, text=True)
    rust_bin = tmp / "http_bench_rust"
    subprocess.run(
        ["rustc", "-O", "-o", str(rust_bin), str(REFERENCES / "http_bench_rust.rs")],
        check=True, capture_output=True, text=True)
    return {
        "loadgen": loadgen,
        "nevaarize_server": binary,
        "go_server": go_bin,
        "rust_server": rust_bin,
        "node_script": REFERENCES / "http_bench_node.js",
        "python_script": REFERENCES / "http_bench_python.py",
    }


def server_commands(name: str, port: int, tools: dict[str, Path]) -> tuple[list[str], dict[str, str]]:
    env = os.environ.copy()
    if name == "nevaarize":
        env["NEVAARIZE_HTTP_BIND_ADDR"] = "127.0.0.1"
        return [str(tools["nevaarize_server"]), str(FIXTURE), str(port)], env
    if name == "go":
        return [str(tools["go_server"]), str(port)], env
    if name == "rust":
        return [str(tools["rust_server"]), str(port)], env
    if name == "node":
        return ["node", str(tools["node_script"]), str(port)], env
    if name == "python":
        return [sys.executable, str(tools["python_script"]), str(port)], env
    raise ValueError(name)


def start_server(name: str, port: int, tools: dict[str, Path]) -> subprocess.Popen:
    command, env = server_commands(name, port, tools)
    process = subprocess.Popen(
        command, cwd=ROOT, env=env,
        stdout=subprocess.PIPE if name == "nevaarize" else subprocess.DEVNULL,
        stderr=subprocess.PIPE if name == "nevaarize" else subprocess.DEVNULL,
        text=True)
    wait_port(port, process)
    if name == "nevaarize" and process.stdout is not None:
        line = process.stdout.readline().strip()
        if not line.isdigit() or int(line) != port:
            stop_process(process)
            raise RuntimeError(f"nevaarize printed unexpected port line: {line!r}")
    return process


def main() -> int:
    parser = argparse.ArgumentParser(description="Comparative HTTP backend benchmark")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--threads", type=int, default=8)
    parser.add_argument("--requests", type=int, default=3000)
    parser.add_argument("--implementations", default="nevaarize,go,rust,node,python")
    parser.add_argument("--json-out", default=None)
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    implementations = [name.strip() for name in args.implementations.split(",") if name.strip()]
    results: dict[str, list[dict]] = {}
    with tempfile.TemporaryDirectory(prefix="nevaarize-http-bench-") as tmp_dir:
        tmp = Path(tmp_dir)
        tools = build_tools(tmp, binary)
        for mode in ("health", "echo"):
            for name in implementations:
                port = free_port()
                process = start_server(name, port, tools)
                round_rps: list[float] = []
                failures: list[str] = []
                try:
                    for _ in range(args.rounds):
                        proc = subprocess.run(
                            [str(tools["loadgen"]), "--port", str(port), "--mode", mode,
                             "--threads", str(args.threads), "--requests", str(args.requests)],
                            capture_output=True, text=True, timeout=60)
                        if proc.returncode != 0:
                            failures.append(proc.stdout.strip() or proc.stderr.strip())
                            continue
                        payload = json.loads(proc.stdout.strip())
                        round_rps.append(float(payload["rps"]))
                    rss = peak_rss_kb(process.pid)
                finally:
                    stop_process(process)
                entry = {
                    "implementation": name,
                    "mode": mode,
                    "rounds": round_rps,
                    "median_rps": statistics.median(round_rps) if round_rps else 0.0,
                    "peak_rss_kb": rss,
                    "failures": failures,
                }
                results.setdefault(name, []).append(entry)
                print(f"{mode:6s} {name:10s} median={entry['median_rps']:10.0f} rps "
                      f"peak={rss:6d} KB rounds={','.join(f'{x:.0f}' for x in round_rps)}"
                      + (f" failures={len(failures)}" if failures else ""), flush=True)
    if args.json_out:
        Path(args.json_out).write_text(json.dumps(results, indent=2), encoding="utf-8")
    failures = any(entry["failures"] for entries in results.values() for entry in entries)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
