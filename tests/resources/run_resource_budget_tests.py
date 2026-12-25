#!/usr/bin/env python3
"""Verify realtime smart dynamic resource budget limits."""

from __future__ import annotations

import argparse
import os
import select
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURE_DIR = Path(__file__).resolve().parent
STATS_FIXTURE = FIXTURE_DIR / "resource_stats_fixture.nva"
DYNAMIC_FIXTURE = FIXTURE_DIR / "resource_dynamic_fixture.nva"

KiB = 1024
MiB = 1024 * 1024
GiB = 1024 * 1024 * 1024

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


def write_file(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def percent_of(value: int, percent: int) -> int:
    if value == 0 or percent == 0:
        return 0
    return (value // 100) * percent + ((value % 100) * percent) // 100


def clamp_size(value: int, low: int, high: int) -> int:
    if value < low:
        return low
    if value > high:
        return high
    return value


def expected_gc(
    headroom: int,
    own_rss: int,
    memory_pressure: float = 0.0,
) -> int:
    available = headroom + own_rss
    usable = percent_of(available, 80)
    if memory_pressure >= 75.0:
        usable = percent_of(usable, 50)
    elif memory_pressure >= 50.0:
        usable = percent_of(usable, 70)
    elif memory_pressure >= 25.0:
        usable = percent_of(usable, 85)
    return max(32 * MiB, percent_of(usable, 90))


def setup_fixture(
    root: Path,
    mode: str = "v2",
    *,
    memory_limit: int = GiB,
    memory_current: int = 256 * MiB,
    inactive_file: int = 64 * MiB,
    memory_max_text: str | None = None,
    cpu_quota_us: int = 200000,
    cpu_period_us: int = 100000,
    host_total: int = 64 * GiB,
    host_available: int = 48 * GiB,
    own_rss_kb: int = 32768,
    memory_pressure: float | None = None,
    cpu_pressure: float | None = None,
    create_host_meminfo: bool = True,
) -> None:
    write_file(root / "proc" / "self" / "status", f"VmRSS: {own_rss_kb} kB\nCpus_allowed_list:\t0-3\n")
    if create_host_meminfo:
        write_file(
            root / "proc" / "meminfo",
            f"MemTotal: {host_total // KiB} kB\n"
            f"MemAvailable: {host_available // KiB} kB\n"
            f"MemFree: {host_available // KiB} kB\n",
        )
    else:
        meminfo = root / "proc" / "meminfo"
        if meminfo.exists():
            meminfo.unlink()
    if memory_pressure is not None:
        write_file(
            root / "proc" / "pressure" / "memory",
            f"some avg10={memory_pressure:.2f} avg60=0.00 avg90=0.00 total=0\n",
        )
    if cpu_pressure is not None:
        write_file(
            root / "proc" / "pressure" / "cpu",
            f"some avg10={cpu_pressure:.2f} avg60=0.00 avg90=0.00 total=0\n",
        )

    if mode == "v2":
        write_file(root / "proc" / "self" / "cgroup", "0::/test\n")
        cg = root / "sys" / "fs" / "cgroup" / "test"
        max_text = memory_max_text if memory_max_text is not None else str(memory_limit)
        write_file(cg / "memory.max", max_text + "\n")
        write_file(cg / "memory.current", f"{memory_current}\n")
        write_file(cg / "memory.stat", f"anon {memory_current}\ninactive_file {inactive_file}\n")
        write_file(cg / "cpu.max", f"{cpu_quota_us} {cpu_period_us}\n")
    elif mode == "host":
        write_file(root / "proc" / "self" / "cgroup", "0::/\n")
        cg = root / "sys" / "fs" / "cgroup"
        write_file(cg / "cpu.max", f"{cpu_quota_us} {cpu_period_us}\n")
    elif mode == "v1":
        write_file(
            root / "proc" / "self" / "cgroup",
            "12:memory:/test\n14:cpu,cpuacct:/test\n",
        )
        mem = root / "sys" / "fs" / "cgroup" / "memory" / "test"
        write_file(mem / "memory.limit_in_bytes", f"{memory_limit}\n")
        write_file(mem / "memory.usage_in_bytes", f"{memory_current}\n")
        write_file(mem / "memory.stat", f"total_inactive_file {inactive_file}\n")
        cpu = root / "sys" / "fs" / "cgroup" / "cpu,cpuacct" / "test"
        write_file(cpu / "cpu.cfs_quota_us", f"{cpu_quota_us}\n")
        write_file(cpu / "cpu.cfs_period_us", f"{cpu_period_us}\n")
    else:
        raise ValueError(f"unsupported fixture mode: {mode}")


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("NEVAARIZE_")}
    env["NEVAARIZE_RESOURCE_REFRESH_MS"] = "10"
    if extra:
        env.update(extra)
    return env


def parse_stats(stdout: str) -> dict[str, int]:
    stats: dict[str, int] = {}
    for line in stdout.splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        try:
            stats[key.strip()] = int(value.strip())
        except ValueError:
            continue
    return stats


def run_stats(
    binary: Path,
    root: Path,
    env_extra: dict[str, str] | None = None,
) -> tuple[int, dict[str, int], str]:
    env = clean_env({"NEVAARIZE_RESOURCE_TEST_ROOT": str(root), **(env_extra or {})})
    proc = subprocess.run(
        [str(binary), str(STATS_FIXTURE)],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )
    return proc.returncode, parse_stats(proc.stdout), proc.stdout + proc.stderr


def read_tagged_line(proc: subprocess.Popen, timeout: float = 5.0) -> dict[str, int]:
    if proc.stdout is None:
        return {}
    ready, _, _ = select.select([proc.stdout], [], [], timeout)
    if not ready:
        raise TimeoutError("timed out waiting for fixture snapshot")
    line = proc.stdout.readline()
    if not line:
        return {}
    tokens = line.strip().split()
    result: dict[str, int] = {}
    if tokens:
        result["tag"] = tokens[0]
    for token in tokens[1:]:
        if "=" not in token:
            continue
        key, value = token.split("=", 1)
        try:
            result[key] = int(value)
        except ValueError:
            pass
    return result


def dynamic_update_check(binary: Path, tmp: Path) -> None:
    root = tmp / "dynamic"
    setup_fixture(
        root,
        mode="v2",
        memory_limit=GiB,
        memory_current=128 * MiB,
        inactive_file=0,
        cpu_quota_us=400000,
        cpu_period_us=100000,
        own_rss_kb=32768,
    )
    env = clean_env({
        "NEVAARIZE_RESOURCE_TEST_ROOT": str(root),
        "NEVAARIZE_RESOURCE_REFRESH_MS": "10",
    })
    proc = subprocess.Popen(
        [str(binary), str(DYNAMIC_FIXTURE)],
        cwd=ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    cg = root / "sys" / "fs" / "cgroup" / "test"
    t0 = read_tagged_line(proc)
    write_file(cg / "memory.current", f"{1000 * MiB}\n")
    write_file(cg / "memory.stat", "anon 0\ninactive_file 0\n")
    t1 = read_tagged_line(proc)
    write_file(cg / "memory.current", f"{128 * MiB}\n")
    write_file(cg / "memory.stat", "anon 0\ninactive_file 0\n")
    t2 = read_tagged_line(proc)
    try:
        out, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate(timeout=5)
    check(proc.returncode == 0, "dynamic fixture exits cleanly", f"rc={proc.returncode} {err[-200:]}")
    check(
        t0.get("smartLimits") == 1 and t0.get("budgetSource") == 2 and
        t0.get("staleBudget") == 0 and t0.get("memoryBudgetBytes", 0) > 500 * MiB,
        "realtime baseline uses cgroup smart budget",
        f"t0={t0}",
    )
    check(
        t1.get("memoryBudgetBytes", 0) < t0.get("memoryBudgetBytes", 0) // 4 and
        t1.get("activeBodyBudget", 0) < t0.get("activeBodyBudget", 0) // 4 and
        t1.get("asyncQueueLimit", 0) < t0.get("asyncQueueLimit", 0) // 4,
        "realtime pressure shrinks derived limits quickly",
        f"t0={t0} t1={t1}",
    )
    check(
        t2.get("memoryBudgetBytes", 0) > t1.get("memoryBudgetBytes", 0) * 4 and
        t2.get("activeBodyBudget", 0) > t1.get("activeBodyBudget", 0) * 4 and
        t2.get("smartLimits") == 1 and t2.get("staleBudget") == 0,
        "realtime idle headroom restores derived limits",
        f"t1={t1} t2={t2}",
    )


def stale_check(binary: Path, tmp: Path) -> None:
    root = tmp / "stale"
    setup_fixture(root, mode="v2", memory_limit=GiB, memory_current=128 * MiB, inactive_file=0)
    env = clean_env({
        "NEVAARIZE_RESOURCE_TEST_ROOT": str(root),
        "NEVAARIZE_RESOURCE_REFRESH_MS": "10",
    })
    proc = subprocess.Popen(
        [str(binary), str(DYNAMIC_FIXTURE)],
        cwd=ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    t0 = read_tagged_line(proc)
    cg = root / "sys" / "fs" / "cgroup" / "test"
    for name in ("memory.max", "memory.current", "memory.stat", "cpu.max"):
        path = cg / name
        if path.exists():
            path.unlink()
    meminfo = root / "proc" / "meminfo"
    if meminfo.exists():
        meminfo.unlink()
    t1 = read_tagged_line(proc)
    try:
        _, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        _, err = proc.communicate(timeout=5)
    check(
        t1.get("staleBudget") == 1 and
        t1.get("memoryBudgetBytes") == t0.get("memoryBudgetBytes") and
        proc.returncode == 0,
        "probe failure marks stale and keeps last valid limits",
        f"t0={t0} t1={t1} rc={proc.returncode} {err[-200:]}",
    )


def start_http_server(binary: Path, env: dict[str, str]) -> tuple[subprocess.Popen, int]:
    fixture = ROOT / "tests" / "adequacy" / "fixtures" / "httpAdequacyServer.nva"
    proc = subprocess.Popen(
        [str(binary), str(fixture)],
        cwd=ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if proc.stdout is None:
        return proc, 0
    ready, _, _ = select.select([proc.stdout], [], [], 5.0)
    if not ready:
        return proc, 0
    line = proc.stdout.readline().strip()
    return proc, int(line) if line.isdigit() else 0


def stop_http_server(proc: subprocess.Popen) -> None:
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5)


def read_status_line(conn: socket.socket) -> bytes:
    data = b""
    conn.settimeout(3.0)
    while b"\r\n" not in data and len(data) < 4096:
        chunk = conn.recv(4096)
        if not chunk:
            break
        data += chunk
    return data.split(b"\r\n", 1)[0]


def http_admission_checks(binary: Path, tmp: Path) -> None:
    root = tmp / "http-admission"
    setup_fixture(
        root,
        mode="host",
        host_total=64 * MiB,
        host_available=4 * MiB,
        own_rss_kb=1024,
        cpu_quota_us=100000,
        cpu_period_us=100000,
    )
    env = clean_env({
        "NEVAARIZE_RESOURCE_TEST_ROOT": str(root),
        "NEVAARIZE_HTTP_BIND_ADDR": "127.0.0.1",
        "NEVAARIZE_HTTP_WORKERS": "2",
        "NEVAARIZE_HTTP_READ_TIMEOUT_MS": "3000",
        "NEVAARIZE_RESOURCE_REFRESH_MS": "20",
    })
    proc, port = start_http_server(binary, env)
    holders: list[socket.socket] = []
    status = b""
    try:
        if port > 0:
            for _ in range(64):
                holders.append(socket.create_connection(("127.0.0.1", port), timeout=3.0))
            time.sleep(0.3)
            with socket.create_connection(("127.0.0.1", port), timeout=3.0) as probe:
                probe.sendall(b"GET /hello HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n")
                status = read_status_line(probe)
    finally:
        for holder in holders:
            try:
                holder.close()
            except OSError:
                pass
        stop_http_server(proc)
    check(
        port > 0 and status.startswith(b"HTTP/1.1 503"),
        "derived memory-sized connection cap rejects excess load with 503",
        f"port={port} status={status!r}",
    )

    body_env = clean_env({
        "NEVAARIZE_RESOURCE_TEST_ROOT": str(root),
        "NEVAARIZE_HTTP_BIND_ADDR": "127.0.0.1",
        "NEVAARIZE_HTTP_WORKERS": "4",
        "NEVAARIZE_HTTP_READ_TIMEOUT_MS": "2000",
        "NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET": "100",
    })
    proc, port = start_http_server(binary, body_env)
    first: socket.socket | None = None
    body_status = b""
    try:
        if port > 0:
            first = socket.create_connection(("127.0.0.1", port), timeout=3.0)
            first.sendall(
                b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                b"Content-Length: 80\r\nConnection: close\r\n\r\n"
            )
            time.sleep(0.2)
            with socket.create_connection(("127.0.0.1", port), timeout=3.0) as second:
                second.sendall(
                    b"POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                    b"Content-Length: 80\r\nConnection: close\r\n\r\n" + b"x" * 80
                )
                body_status = read_status_line(second)
    finally:
        if first is not None:
            try:
                first.close()
            except OSError:
                pass
        stop_http_server(proc)
    check(
        port > 0 and body_status.startswith(b"HTTP/1.1 503"),
        "active body byte budget rejects concurrent body admission with 503",
        f"port={port} status={body_status!r}",
    )


def behavior_checks(binary: Path, tmp: Path) -> None:
    low_root = tmp / "behavior"
    setup_fixture(
        low_root,
        mode="host",
        host_total=32 * MiB,
        host_available=16 * MiB,
        own_rss_kb=2048,
        cpu_quota_us=400000,
        cpu_period_us=100000,
    )
    gc_script = tmp / "gc_derived_limit.nva"
    write_file(
        gc_script,
        "caught = 0\n"
        "try {\n"
        "    s = \"0123456789abcdef\"\n"
        "    i = 0\n"
        "    while (i < 28) {\n"
        "        s = s + s\n"
        "        i = i + 1\n"
        "    }\n"
        "} catch (err) {\n"
        "    caught = 1\n"
        "}\n"
        "if (caught == 1) { print(\"[PASS] gc-derived-budget\") } else { print(\"[FAIL] gc-derived-budget\") }\n",
    )
    proc = subprocess.run(
        [str(binary), str(gc_script)],
        cwd=ROOT,
        env=clean_env({"NEVAARIZE_RESOURCE_TEST_ROOT": str(low_root)}),
        capture_output=True,
        text=True,
        timeout=30,
    )
    check(
        proc.returncode == 0 and "[PASS] gc-derived-budget" in proc.stdout,
        "derived GC heap budget produces catchable OOM without crash",
        f"rc={proc.returncode} out={proc.stdout[-200:]} err={proc.stderr[-200:]}",
    )

    handle_script = tmp / "handle_derived_limit.nva"
    write_file(
        handle_script,
        "import stdlib buffer as b\n"
        "handles = []\n"
        "i = 0\n"
        "while (i < 1100) {\n"
        "    h = b.create(0)\n"
        "    if (h <= 0) {\n"
        "        i = 10000\n"
        "    } else {\n"
        "        handles.push(h)\n"
        "        i = i + 1\n"
        "    }\n"
        "}\n"
        "count = len(handles)\n"
        "j = 0\n"
        "while (j < count) {\n"
        "    b.free(handles[j])\n"
        "    j = j + 1\n"
        "}\n"
        "if (count == 1024) { print(\"[PASS] handle-derived-limit\") } else { print(\"[FAIL] handle-derived-limit\", count) }\n",
    )
    proc = subprocess.run(
        [str(binary), str(handle_script)],
        cwd=ROOT,
        env=clean_env({"NEVAARIZE_RESOURCE_TEST_ROOT": str(low_root)}),
        capture_output=True,
        text=True,
        timeout=30,
    )
    check(
        proc.returncode == 0 and "[PASS] handle-derived-limit" in proc.stdout,
        "derived handle cap fails closed after capacity floor",
        f"rc={proc.returncode} out={proc.stdout[-200:]} err={proc.stderr[-200:]}",
    )

    orch_script = tmp / "orchestrator_derived_limit.nva"
    write_file(
        orch_script,
        "import stdlib orchestrator as o\n"
        "h = o.health()\n"
        "print(\"maxJobs=\" + h[\"maxJobs\"])\n",
    )
    proc = subprocess.run(
        [str(binary), str(orch_script)],
        cwd=ROOT,
        env=clean_env({"NEVAARIZE_RESOURCE_TEST_ROOT": str(low_root)}),
        capture_output=True,
        text=True,
        timeout=30,
    )
    check(
        proc.returncode == 0 and proc.stdout.strip() == "maxJobs=24",
        "orchestrator job cap derives from realtime CPU budget",
        f"rc={proc.returncode} out={proc.stdout[-200:]} err={proc.stderr[-200:]}",
    )

    http_admission_checks(binary, tmp)


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize dynamic resource budget tests")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="nva-resource-") as temp_dir:
        tmp = Path(temp_dir)

        cg2_root = tmp / "cg2"
        setup_fixture(cg2_root, mode="v2")
        rc, stats, raw = run_stats(binary, cg2_root)
        headroom = GiB - (256 * MiB - 64 * MiB)
        expected = expected_gc(headroom, 32 * MiB)
        check(
            rc == 0 and stats.get("smartLimits") == 1 and
            stats.get("budgetSource") == 2 and stats.get("staleBudget") == 0 and
            stats.get("memoryBudgetBytes") == expected,
            "cgroup v2 finite limit ignores host meminfo and derives GC budget",
            f"rc={rc} stats={stats} expected={expected} raw={raw[-300:]}",
        )
        usable = percent_of(headroom + 32 * MiB, 80)
        check(
            stats.get("maxConnections") == clamp_size(min(usable // (64 * KiB), 256), 64, 16384) and
            stats.get("workers") == 2 and
            stats.get("activeBodyBudget") == clamp_size(usable // 4, 1 * MiB, 512 * MiB) and
            stats.get("bufferMaxTotalBytes") == clamp_size(usable // 4, 8 * MiB, 512 * MiB) and
            stats.get("bufferMaxBytes") == clamp_size(usable // 4, 8 * MiB, 512 * MiB),
            "cgroup v2 derives HTTP, worker, body, and buffer limits",
            f"stats={stats} usable={usable}",
        )

        host_root = tmp / "host"
        setup_fixture(
            host_root,
            mode="host",
            host_total=8 * GiB,
            host_available=4 * GiB,
            own_rss_kb=32768,
            cpu_quota_us=200000,
        )
        rc, stats, raw = run_stats(binary, host_root)
        host_expected = expected_gc(4 * GiB, 32 * MiB)
        check(
            rc == 0 and stats.get("smartLimits") == 1 and
            stats.get("budgetSource") == 1 and
            stats.get("memoryBudgetBytes") == host_expected and
            stats.get("memoryBudgetBytes") > GiB,
            "host fallback uses MemAvailable realtime headroom",
            f"rc={rc} stats={stats} expected={host_expected} raw={raw[-300:]}",
        )

        low_root = tmp / "low"
        high_root = tmp / "high"
        setup_fixture(
            low_root,
            mode="host",
            host_total=64 * MiB,
            host_available=32 * MiB,
            own_rss_kb=1024,
            cpu_quota_us=3200000,
        )
        setup_fixture(
            high_root,
            mode="host",
            host_total=8 * GiB,
            host_available=4 * GiB,
            own_rss_kb=16384,
            cpu_quota_us=3200000,
        )
        _, low_stats, _ = run_stats(binary, low_root)
        _, high_stats, _ = run_stats(binary, high_root)
        check(
            high_stats.get("memoryBudgetBytes", 0) > low_stats.get("memoryBudgetBytes", 0) * 4 and
            high_stats.get("maxConnections", 0) > low_stats.get("maxConnections", 0) and
            high_stats.get("activeBodyBudget", 0) > low_stats.get("activeBodyBudget", 0) and
            high_stats.get("bufferMaxBytes", 0) > low_stats.get("bufferMaxBytes", 0) and
            high_stats.get("asyncQueueLimit", 0) > low_stats.get("asyncQueueLimit", 0) and
            high_stats.get("maxHandles", 0) > low_stats.get("maxHandles", 0),
            "high-capacity environment expands derived limits beyond small host",
            f"low={low_stats} high={high_stats}",
        )

        v1_root = tmp / "v1"
        setup_fixture(
            v1_root,
            mode="v1",
            memory_limit=512 * MiB,
            memory_current=128 * MiB,
            inactive_file=16 * MiB,
            own_rss_kb=16384,
            cpu_quota_us=100000,
        )
        rc, stats, raw = run_stats(binary, v1_root)
        v1_expected = expected_gc(512 * MiB - (128 * MiB - 16 * MiB), 16 * MiB)
        check(
            rc == 0 and stats.get("budgetSource") == 3 and
            stats.get("smartLimits") == 1 and
            stats.get("memoryBudgetBytes") == v1_expected,
            "cgroup v1 finite limits derive budget without host contamination",
            f"rc={rc} stats={stats} expected={v1_expected} raw={raw[-300:]}",
        )

        pressure_root = tmp / "pressure"
        setup_fixture(
            pressure_root,
            mode="v2",
            memory_pressure=90.0,
            cpu_pressure=90.0,
            cpu_quota_us=800000,
        )
        normal_root = tmp / "normal"
        setup_fixture(normal_root, mode="v2", cpu_quota_us=800000)
        _, pressure_stats, _ = run_stats(binary, pressure_root)
        _, normal_stats, _ = run_stats(binary, normal_root)
        check(
            pressure_stats.get("memoryBudgetBytes", 0) <= normal_stats.get("memoryBudgetBytes", 0) * 55 // 100 and
            pressure_stats.get("maxConnections", 0) <= normal_stats.get("maxConnections", 0) * 55 // 100 and
            pressure_stats.get("activeBodyBudget", 0) <= normal_stats.get("activeBodyBudget", 0) * 55 // 100,
            "PSI pressure tightens memory and CPU-derived limits",
            f"normal={normal_stats} pressure={pressure_stats}",
        )

        override_env = {
            "NEVAARIZE_HTTP_MAX_CONNECTIONS": "7",
            "NEVAARIZE_HTTP_MAX_BODY_BYTES": "1234",
            "NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET": "4321",
            "NEVAARIZE_HTTP_WORKERS": "3",
            "NEVAARIZE_MAX_MEMORY_BYTES": "1048576",
            "NEVAARIZE_BUFFER_MAX_BYTES": "64",
            "NEVAARIZE_BUFFER_MAX_TOTAL_BYTES": "128",
            "NEVAARIZE_MAX_ASYNC_QUEUE": "5",
            "NEVAARIZE_MAX_HANDLES": "9",
        }
        rc, stats, raw = run_stats(binary, cg2_root, override_env)
        check(
            rc == 0 and
            stats.get("maxConnections") == 7 and
            stats.get("maxBodyBytes") == 1234 and
            stats.get("activeBodyBudget") == 4321 and
            stats.get("workers") == 3 and
            stats.get("memoryBudgetBytes") == 1048576 and
            stats.get("bufferMaxBytes") == 64 and
            stats.get("bufferMaxTotalBytes") == 128 and
            stats.get("asyncQueueLimit") == 5 and
            stats.get("maxHandles") == 9,
            "explicit env overrides take precedence over smart defaults",
            f"rc={rc} stats={stats} raw={raw[-200:]}",
        )

        zero_env = {
            "NEVAARIZE_HTTP_MAX_CONNECTIONS": "0",
            "NEVAARIZE_HTTP_MAX_BODY_BYTES": "0",
            "NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET": "0",
            "NEVAARIZE_HTTP_WORKERS": "0",
            "NEVAARIZE_MAX_MEMORY_BYTES": "0",
            "NEVAARIZE_BUFFER_MAX_BYTES": "0",
            "NEVAARIZE_BUFFER_MAX_TOTAL_BYTES": "0",
            "NEVAARIZE_MAX_ASYNC_QUEUE": "0",
            "NEVAARIZE_MAX_HANDLES": "0",
        }
        rc, stats, raw = run_stats(binary, cg2_root, zero_env)
        check(
            rc == 0 and
            stats.get("maxConnections") == 0 and
            stats.get("maxBodyBytes") == 0 and
            stats.get("activeBodyBudget") == 0 and
            stats.get("workers") == 2 and
            stats.get("memoryBudgetBytes") == 0 and
            stats.get("bufferMaxBytes") == 0 and
            stats.get("bufferMaxTotalBytes") == 0 and
            stats.get("asyncQueueLimit") == 0 and
            stats.get("maxHandles") == 0,
            "explicit zero keeps documented unlimited semantics",
            f"rc={rc} stats={stats} raw={raw[-200:]}",
        )

        rc, stats, raw = run_stats(binary, cg2_root, {"NEVAARIZE_SMART_LIMITS": "0"})
        check(
            rc == 0 and stats.get("smartLimits") == 0 and
            stats.get("maxConnections") == 1024 and
            stats.get("maxBodyBytes") == 16 * MiB and
            stats.get("activeBodyBudget") == 0 and
            stats.get("workers") == 2 and
            stats.get("memoryBudgetBytes") == GiB and
            stats.get("bufferMaxBytes") == 0 and
            stats.get("bufferMaxTotalBytes") == 0 and
            stats.get("asyncQueueLimit") == 0 and
            stats.get("maxHandles") == 0,
            "smart-off restores legacy static defaults",
            f"rc={rc} stats={stats} raw={raw[-200:]}",
        )

        expected_derived = stats.get("maxConnections")
        rc, stats, _ = run_stats(binary, cg2_root, {"NEVAARIZE_HTTP_MAX_CONNECTIONS": "bad"})
        check(
            rc == 0 and stats.get("smartLimits") == 1 and
            stats.get("maxConnections", 0) > 0 and
            stats.get("maxConnections") != 0,
            "invalid env value falls back to safe smart derivation",
            f"rc={rc} stats={stats} expected_legacy={expected_derived}",
        )

        rc, quiet_stats, _ = run_stats(binary, cg2_root)
        rc_log, logged_stats, _ = run_stats(
            binary, cg2_root, {"NEVAARIZE_RESOURCE_LOG": "1"})
        env_log = clean_env({
            "NEVAARIZE_RESOURCE_TEST_ROOT": str(cg2_root),
            "NEVAARIZE_RESOURCE_LOG": "1",
        })
        proc_log = subprocess.run(
            [str(binary), str(STATS_FIXTURE)],
            cwd=ROOT,
            env=env_log,
            capture_output=True,
            text=True,
            timeout=30,
        )
        check(
            proc_log.returncode == 0 and
            "[resource]" in proc_log.stderr and
            "source=cgroup_v2" in proc_log.stderr and
            "smart=1" in proc_log.stderr,
            "startup resource log reports source and smart state",
            f"rc={proc_log.returncode} stderr={proc_log.stderr[-300:]}",
        )

        low_buffer_root = tmp / "low-buffer"
        setup_fixture(
            low_buffer_root,
            mode="host",
            host_total=64 * MiB,
            host_available=32 * MiB,
            own_rss_kb=4096,
            cpu_quota_us=100000,
        )
        buffer_script = tmp / "buffer_derived_limit.nva"
        write_file(
            buffer_script,
            "import stdlib buffer as b\n"
            "big = b.create(67108864)\n"
            "small = b.create(1024)\n"
            "if (big <= 0 and small > 0) { print(\"[PASS] buffer-derived-limit\") } else { print(\"[FAIL] buffer-derived-limit\", big, small) }\n"
            "if (small > 0) { b.free(small) }\n",
        )
        proc = subprocess.run(
            [str(binary), str(buffer_script)],
            cwd=ROOT,
            env=clean_env({"NEVAARIZE_RESOURCE_TEST_ROOT": str(low_buffer_root)}),
            capture_output=True,
            text=True,
            timeout=30,
        )
        check(
            proc.returncode == 0 and "[PASS] buffer-derived-limit" in proc.stdout,
            "derived buffer cap rejects oversized allocation and allows small buffer",
            f"rc={proc.returncode} out={proc.stdout[-200:]} err={proc.stderr[-200:]}",
        )

        behavior_checks(binary, tmp)
        dynamic_update_check(binary, tmp)
        stale_check(binary, tmp)

    print("=" * 80)
    print(f"Summary: {passed}/{total} resource budget checks passed")
    if passed != total:
        return 1
    print(f"[PASS] resource budget suite: {passed}/{total} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
