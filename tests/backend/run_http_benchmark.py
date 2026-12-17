#!/usr/bin/env python3
"""Comparative HTTP backend benchmark for Nevaarize and reference languages."""

from __future__ import annotations

import argparse
import json
import os
import select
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


def run_measured_loadgen(loadgen: Path, port: int, mode: str, threads: int, requests: int,
                         hold_ms: int, server_pid: int, timeout: float = 60.0):
    command = [str(loadgen), "--port", str(port), "--mode", mode,
               "--threads", str(threads), "--requests", str(requests),
               "--hold-ms", str(hold_ms)]
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        line = ""
        if process.stdout is not None:
            ready, _, _ = select.select([process.stdout], [], [], timeout)
            if ready:
                line = process.stdout.readline()
        cpu_after = process_cpu_seconds(server_pid) if line else process_cpu_seconds(server_pid)
        try:
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=3)
            return None, cpu_after, "loadgen timed out"
        _, stderr = process.communicate(timeout=5)
        if process.returncode != 0:
            return None, cpu_after, stderr.strip() or line.strip() or f"loadgen exited {process.returncode}"
        if not line:
            return None, cpu_after, "loadgen produced no result"
        try:
            return json.loads(line.strip()), cpu_after, None
        except json.JSONDecodeError as exc:
            return None, cpu_after, f"invalid loadgen json: {exc}"
    finally:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=3)


def peak_rss_kb(pid: int) -> int:
    try:
        with open(f"/proc/{pid}/status", encoding="utf-8") as handle:
            for line in handle:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return 0


def process_cpu_seconds(pid: int) -> float:
    ticks = os.sysconf("SC_CLK_TCK")
    total = 0
    try:
        task_ids = os.listdir(f"/proc/{pid}/task")
    except OSError:
        return 0.0
    for task_id in task_ids:
        try:
            with open(f"/proc/{pid}/task/{task_id}/stat", encoding="utf-8") as handle:
                data = handle.read()
        except OSError:
            continue
        close = data.rfind(")")
        if close < 0:
            continue
        fields = data[close + 2:].split()
        if len(fields) > 12:
            total += int(fields[11]) + int(fields[12])
    return total / ticks


def task_count(pid: int) -> int:
    try:
        return len(os.listdir(f"/proc/{pid}/task"))
    except OSError:
        return 0


def wait_threads_settled(pid: int, timeout: float = 1.0) -> None:
    deadline = time.monotonic() + timeout
    last = -1
    stable = 0
    while time.monotonic() < deadline:
        current = task_count(pid)
        if current == last:
            stable += 1
            if stable >= 3:
                return
        else:
            last = current
            stable = 0
        time.sleep(0.01)


def run_loadgen(loadgen: Path, port: int, mode: str, threads: int, requests: int,
                hold_ms: int = 0, timeout: float = 60.0) -> tuple[dict | None, str | None]:
    command = [str(loadgen), "--port", str(port), "--mode", mode,
               "--threads", str(threads), "--requests", str(requests)]
    if hold_ms > 0:
        command.extend(["--hold-ms", str(hold_ms)])
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        line = process.stdout.readline() if process.stdout is not None else ""
        if hold_ms <= 0:
            stdout, stderr = process.communicate(timeout=timeout)
            line = line or stdout.strip()
        else:
            try:
                process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3)
                return None, "loadgen timed out during hold window"
            stdout, stderr = process.communicate(timeout=5)
            line = line or stdout.strip()
        if process.returncode != 0:
            return None, stderr.strip() or line.strip() or f"loadgen exited {process.returncode}"
        if not line:
            return None, "loadgen produced no result"
        return json.loads(line.strip()), None
    finally:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=3)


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
    parser.add_argument("--requests", type=int, default=1000)
    parser.add_argument("--warmup", type=int, default=500)
    parser.add_argument("--hold-ms", type=int, default=150)
    parser.add_argument("--target-seconds", type=float, default=1.0)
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
            measurements: dict[str, dict] = {
                name: {"rps": [], "cpu": [], "rss": [], "failures": [], "requests": args.requests}
                for name in implementations
            }
            for round_index in range(args.rounds):
                rotation = round_index % len(implementations)
                ordered = implementations[rotation:] + implementations[:rotation]
                for name in ordered:
                    info = measurements[name]
                    port = free_port()
                    process = start_server(name, port, tools)
                    try:
                        warmup_rate = 0.0
                        if args.warmup > 0:
                            warmup_payload, warmup_error = run_loadgen(
                                tools["loadgen"], port, mode, args.threads, args.warmup,
                                hold_ms=0, timeout=60.0)
                            if warmup_error:
                                info["failures"].append(f"warmup: {warmup_error}")
                            elif warmup_payload is not None:
                                warmup_rate = float(warmup_payload.get("rps", 0.0))
                        requests = args.requests
                        if warmup_rate > 0.0 and args.target_seconds > 0.0:
                            scaled = int(warmup_rate * args.target_seconds)
                            requests = max(requests, min(500000, scaled))
                        info["requests"] = requests
                        wait_threads_settled(process.pid)
                        time.sleep(0.02)
                        cpu_before = process_cpu_seconds(process.pid)
                        payload, cpu_after, error = run_measured_loadgen(
                            tools["loadgen"], port, mode, args.threads, requests,
                            args.hold_ms, process.pid, timeout=120.0)
                        rss = peak_rss_kb(process.pid)
                        if error or payload is None:
                            info["failures"].append(error or "loadgen failed")
                            continue
                        measured_requests = max(1, int(payload.get("ok", requests)))
                        cpu_us = max(0.0, cpu_after - cpu_before) * 1_000_000.0 / measured_requests
                        info["rps"].append(float(payload["rps"]))
                        info["cpu"].append(cpu_us)
                        info["rss"].append(rss)
                    finally:
                        stop_process(process)
            for name in implementations:
                info = measurements[name]
                rss = int(statistics.median(info["rss"])) if info["rss"] else 0
                entry = {
                    "implementation": name,
                    "mode": mode,
                    "rounds": info["rps"],
                    "median_rps": statistics.median(info["rps"]) if info["rps"] else 0.0,
                    "cpu_us_rounds": info["cpu"],
                    "median_cpu_us_per_request": statistics.median(info["cpu"]) if info["cpu"] else 0.0,
                    "peak_rss_kb": rss,
                    "peak_rss_kb_rounds": info["rss"],
                    "failures": info["failures"],
                }
                results.setdefault(name, []).append(entry)
                cpu_text = (f"{entry['median_cpu_us_per_request']:6.2f} us/req"
                            if info["cpu"] else "n/a")
                print(f"{mode:6s} {name:10s} median={entry['median_rps']:10.0f} rps "
                      f"cpu={cpu_text} peak={rss:6d} KB "
                      f"rounds={','.join(f'{x:.0f}' for x in info['rps'])}"
                      + (f" failures={len(info['failures'])}" if info["failures"] else ""),
                      flush=True)
    if args.json_out:
        Path(args.json_out).write_text(json.dumps(results, indent=2), encoding="utf-8")
    failures = any(entry["failures"] for entries in results.values() for entry in entries)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
