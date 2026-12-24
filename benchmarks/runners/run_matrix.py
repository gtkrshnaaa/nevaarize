#!/usr/bin/env python3
"""Build, execute, verify, and publish the G001 cross-language benchmark matrix."""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
BENCH_ROOT = HERE.parent
ROOT = BENCH_ROOT.parent
CATALOG_PATH = BENCH_ROOT / "catalog" / "categories.json"
AUDIT_PATH = BENCH_ROOT / "catalog" / "audit_catalog.py"
TARGETS_DIR = BENCH_ROOT / "targets"
BUILD_DIR = BENCH_ROOT / "build"
DEFAULT_OUTPUT = BENCH_ROOT / "results" / "latest"
TARGET_ORDER = [
    "nevaarize", "c", "cpp", "rust", "zig", "go", "luajit", "php", "node",
]


def _benchmark_cpu_spec() -> str:
    override = os.environ.get("BENCH_PIN_CPU")
    if override is not None:
        return override.strip()
    try:
        available = sorted(os.sched_getaffinity(0))
    except (AttributeError, OSError):
        available = []
    if not available:
        return ""
    max_freqs: dict[int, int] = {}
    for cpu in available:
        try:
            path = Path(f"/sys/devices/system/cpu/cpu{cpu}/cpufreq/cpuinfo_max_freq")
            max_freqs[cpu] = int(path.read_text(encoding="ascii").strip())
        except (OSError, ValueError):
            continue
    if max_freqs:
        peak = max(max_freqs.values())
        performance = [str(cpu) for cpu in available if max_freqs.get(cpu) == peak]
        if performance:
            return ",".join(performance)
    return str(available[0])


def _pin_to_benchmark_cpu(command: list[str]) -> list[str]:
    taskset = shutil.which("taskset")
    cpu = _benchmark_cpu_spec()
    if not taskset or not cpu:
        return command
    return [taskset, "-c", cpu, *command]


def build_commands() -> dict[str, list[str]]:
    commands = {
        "nevaarize": [
            str(ROOT / "bin" / "nevaarize"),
            str(TARGETS_DIR / "nevaarize" / "bench_matrix.nva"),
        ],
        "c": [str(BUILD_DIR / "bench_c")],
        "cpp": [str(BUILD_DIR / "bench_cpp")],
        "rust": [str(BUILD_DIR / "bench_rust")],
        "zig": [str(BUILD_DIR / "bench_zig")],
        "go": [str(BUILD_DIR / "bench_go")],
        "luajit": ["luajit", str(TARGETS_DIR / "luajit" / "bench_matrix.lua")],
        "php": [
            "php",
            "-d", "opcache.enable_cli=1",
            "-d", "opcache.jit=1255",
            "-d", "opcache.jit_buffer_size=128M",
            str(TARGETS_DIR / "php" / "bench_matrix.php"),
        ],
        "node": ["node", str(TARGETS_DIR / "node" / "bench_matrix.js")],
    }
    return {target: _pin_to_benchmark_cpu(command) for target, command in commands.items()}


def run_checked(command: list[str], timeout: int = 300, label: str = "") -> None:
    proc = subprocess.run(
        command,
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=timeout,
        env=os.environ.copy(),
    )
    if proc.returncode != 0:
        if proc.stdout:
            print(proc.stdout, file=sys.stderr)
        if proc.stderr:
            print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"{label or 'command'} failed with exit code {proc.returncode}: {command}")


def build_targets() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    jobs = os.environ.get("BUILD_JOBS", "2")
    run_checked(["make", f"-j{jobs}", "release"], timeout=600, label="make release")
    run_checked(
        [
            "gcc", "-O3", "-std=c11", "-pthread",
            "-o", str(BUILD_DIR / "bench_c"),
            str(TARGETS_DIR / "c" / "bench_matrix.c"), "-lm",
        ],
        label="build C target",
    )
    run_checked(
        [
            "g++", "-O3", "-std=c++20", "-pthread",
            "-o", str(BUILD_DIR / "bench_cpp"),
            str(TARGETS_DIR / "cpp" / "bench_matrix.cpp"),
        ],
        label="build C++ target",
    )
    run_checked(
        [
            "rustc", "-O", "--edition", "2021",
            "-o", str(BUILD_DIR / "bench_rust"),
            str(TARGETS_DIR / "rust" / "bench_matrix.rs"),
        ],
        label="build Rust target",
    )
    run_checked(
        [
            "zig", "build-exe", "-O", "ReleaseFast", "-lc",
            f"-femit-bin={BUILD_DIR / 'bench_zig'}",
            str(TARGETS_DIR / "zig" / "bench_matrix.zig"),
        ],
        label="build Zig target",
    )
    run_checked(
        [
            "go", "build", "-o", str(BUILD_DIR / "bench_go"),
            str(TARGETS_DIR / "go" / "bench_matrix.go"),
        ],
        timeout=300,
        label="build Go target",
    )
    for tool in ("luajit", "php", "node"):
        if shutil.which(tool) is None:
            raise RuntimeError(f"missing runtime toolchain: {tool}")


def parse_batch_output(
    proc: subprocess.CompletedProcess[str], expected: list[str], label: str
) -> dict[tuple[str, int, int], tuple[int, int]]:
    if proc.returncode != 0:
        if proc.stdout:
            print(proc.stdout[-4000:], file=sys.stderr)
        if proc.stderr:
            print(proc.stderr[-4000:], file=sys.stderr)
        raise RuntimeError(f"{label} exited with {proc.returncode}")
    results: dict[tuple[str, int, int], tuple[int, int]] = {}
    lines = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    if len(lines) != len(expected):
        raise RuntimeError(
            f"{label} emitted {len(lines)} result lines, expected {len(expected)}"
        )
    for line in lines:
        fields = line.split()
        if len(fields) != 5:
            raise RuntimeError(f"{label} malformed output line: {line!r}")
        op, n_text, seed_text, checksum_text, ns_text = fields
        try:
            key = (op, int(n_text), int(seed_text))
            checksum = int(checksum_text)
            elapsed_ns = int(ns_text)
        except ValueError as exc:
            raise RuntimeError(f"{label} non-integer output line: {line!r}") from exc
        if key in results:
            raise RuntimeError(f"{label} duplicate result for {key}")
        if not 0 <= checksum < 1000003:
            raise RuntimeError(f"{label} checksum out of range for {key}: {checksum}")
        if elapsed_ns <= 0:
            elapsed_ns = 1
        results[key] = (checksum, elapsed_ns)
    expected_keys = []
    for line in expected:
        op, n_text, seed_text = line.split()
        expected_keys.append((op, int(n_text), int(seed_text)))
    if set(results) != set(expected_keys):
        missing = sorted(set(expected_keys) - set(results))[:5]
        extra = sorted(set(results) - set(expected_keys))[:5]
        raise RuntimeError(f"{label} key mismatch missing={missing} extra={extra}")
    return results


def validate_timing_consistency(reported_ns: int, external_ns: int, label: str) -> None:
    if reported_ns <= 0:
        raise RuntimeError(f"{label}: non-positive reported elapsed nanoseconds")
    if external_ns <= 0:
        raise RuntimeError(f"{label}: non-positive external elapsed nanoseconds")
    if reported_ns > external_ns * 1.05 + 1_000_000:
        raise RuntimeError(
            f"{label}: impossible timing reported_ns={reported_ns} external_ns={external_ns}"
        )


def _time_prefix(time_path: str | None, time_output: str | None) -> list[str]:
    if not time_path:
        return []
    args = [time_path, "-f", "%M"]
    if time_output:
        args.extend(["-o", time_output])
    return args


def run_batch(
    target: str, command: list[str], lines: list[str], round_index: int
) -> tuple[dict[tuple[str, int, int], tuple[int, int]], int]:
    if not lines:
        return {}, 0
    time_path = shutil.which("time")
    if time_path and not time_path.startswith("/usr/bin"):
        time_path = "/usr/bin/time" if os.path.exists("/usr/bin/time") else time_path
    time_output = None
    wrapper = command
    if time_path:
        fd, time_output = tempfile.mkstemp(prefix="bench_rss_", suffix=".txt")
        os.close(fd)
        wrapper = _time_prefix(time_path, time_output) + command
    started = time.monotonic_ns()
    try:
        proc = subprocess.run(
            wrapper,
            cwd=ROOT,
            input="\n".join(lines) + "\n",
            capture_output=True,
            text=True,
            timeout=600,
            env=os.environ.copy(),
        )
    finally:
        pass
    wall_ns = time.monotonic_ns() - started
    rss_kb = 0
    if time_output:
        try:
            text = Path(time_output).read_text(encoding="utf-8", errors="replace").strip()
            if text:
                rss_kb = int(text.splitlines()[-1].strip())
        except (OSError, ValueError):
            rss_kb = 0
        finally:
            try:
                os.unlink(time_output)
            except OSError:
                pass
    label = f"target {target} round {round_index}"
    parsed = parse_batch_output(proc, lines, label)
    reported_sum = sum(elapsed for _, elapsed in parsed.values())
    validate_timing_consistency(reported_sum, wall_ns, label)
    return parsed, rss_kb


PROBE_REPEATS = 9


def run_probe(
    target: str, command: list[str], seed: int, round_index: int
) -> tuple[int, float]:
    line = f"noop 0 {seed}\n"
    samples: list[float] = []
    checksum = 0
    for repeat in range(PROBE_REPEATS):
        start = time.perf_counter()
        proc = subprocess.run(
            command,
            cwd=ROOT,
            input=line,
            capture_output=True,
            text=True,
            timeout=120,
            env=os.environ.copy(),
        )
        elapsed_ms = (time.perf_counter() - start) * 1000.0
        label = f"runtime probe {target} round {round_index} sample {repeat}"
        parsed = parse_batch_output(proc, [line.strip()], label)
        checksum, reported_ns = parsed[("noop", 0, seed)]
        validate_timing_consistency(reported_ns, int(elapsed_ms * 1_000_000.0), label)
        samples.append(elapsed_ms)
    return checksum, statistics.median(samples)


def _split_affinity_prefix(command: list[str]) -> tuple[list[str], set[int] | None]:
    if (len(command) >= 4 and os.path.basename(command[0]) == "taskset" and
            command[1] == "-c"):
        try:
            cpus = {int(item) for item in command[2].split(",") if item != ""}
        except ValueError:
            return command, None
        if cpus:
            return command[3:], cpus
    return command, None


def measure_probe_rss(target: str, command: list[str], seed: int) -> int:
    line = f"noop 0 {seed}\n"
    time_path = shutil.which("time")
    if time_path and not time_path.startswith("/usr/bin"):
        time_path = "/usr/bin/time" if os.path.exists("/usr/bin/time") else time_path
    if not time_path:
        return 0
    direct_command, cpus = _split_affinity_prefix(command)
    preexec = None
    if cpus:
        preexec = lambda: os.sched_setaffinity(0, cpus)
    samples: list[int] = []
    for _ in range(3):
        fd, time_output = tempfile.mkstemp(prefix="bench_probe_rss_", suffix=".txt")
        os.close(fd)
        try:
            wrapper = _time_prefix(time_path, time_output) + direct_command
            proc = subprocess.run(
                wrapper,
                cwd=ROOT,
                input=line,
                capture_output=True,
                text=True,
                timeout=120,
                env=os.environ.copy(),
                preexec_fn=preexec,
            )
            parse_batch_output(proc, [line.strip()], f"runtime probe rss {target}")
            text = Path(time_output).read_text(encoding="utf-8", errors="replace").strip()
            if text:
                value = int(text.splitlines()[-1].strip())
                if value > 0:
                    samples.append(value)
        except (OSError, ValueError):
            continue
        finally:
            try:
                os.unlink(time_output)
            except OSError:
                pass
    return int(statistics.median(samples)) if samples else 0


def rotate(items: list[str], offset: int) -> list[str]:
    if not items:
        return items
    offset %= len(items)
    return items[offset:] + items[:offset]


def write_outputs(
    output_dir: Path,
    catalog: dict,
    rounds: int,
    results: dict[str, dict[str, dict]],
    generated_at: str,
    batch_rss: dict[str, list[int]] | None = None,
    probe_rss: dict[str, int] | None = None,
) -> None:
    output_dir.mkdir(parents=True, exist_ok=True)
    targets = catalog["targets"]
    categories = catalog["categories"]
    catalog_bytes = CATALOG_PATH.read_bytes()
    document = {
        "schema_version": 1,
        "goal": "G001",
        "generated_at": generated_at,
        "rounds": rounds,
        "modulus": catalog["modulus"],
        "catalog_sha256": hashlib.sha256(catalog_bytes).hexdigest(),
        "targets": targets,
        "domains": catalog["domains"],
        "category_count": len(categories),
        "checksum_parity": "verified",
        "categories": [],
    }
    total_measured = 0
    total_not_applicable = 0
    for category in categories:
        entry = dict(category)
        entry_results = {}
        for target in targets:
            result = results[category["id"]][target]
            entry_results[target] = result
            if result["status"] == "measured":
                total_measured += 1
            else:
                total_not_applicable += 1
        entry["results"] = entry_results
        document["categories"].append(entry)
    ram_summary = {}
    if batch_rss is not None or probe_rss is not None:
        for target in targets:
            samples = [value for value in (batch_rss or {}).get(target, []) if value > 0]
            startup = (probe_rss or {}).get(target, 0)
            ram_summary[target] = {
                "batch_peak_rss_kb_median": int(statistics.median(samples)) if samples else 0,
                "startup_peak_rss_kb": int(startup),
            }
    document["summary"] = {
        "categories": len(categories),
        "applicable_pairs": total_measured,
        "not_applicable_pairs": total_not_applicable,
        "total_pairs": len(categories) * len(targets),
        "ram": ram_summary,
    }
    (output_dir / "results.json").write_text(
        json.dumps(document, indent=2, sort_keys=False) + "\n", encoding="utf-8"
    )
    with (output_dir / "summary.csv").open("w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow([
            "category_id", "domain", "op", "n", "seed", "kind", "target",
            "status", "value", "unit", "checksum", "median_ns",
            "ram_peak_kb", "reason",
        ])
        for category in categories:
            cid = category["id"]
            for target in targets:
                result = results[cid][target]
                writer.writerow([
                    cid, category["domain"], category["op"], category["n"],
                    category["seed"], category["kind"], target, result["status"],
                    result.get("value", ""), result.get("unit", ""),
                    result.get("checksum", ""), result.get("median_ns", ""),
                    result.get("ram_peak_kb", ""), result.get("reason", ""),
                ])
    domain_counts = {domain: 0 for domain in catalog["domains"]}
    measured_by_target = {target: 0 for target in targets}
    excluded_by_target = {target: 0 for target in targets}
    for category in categories:
        domain_counts[category["domain"]] += 1
        for target in targets:
            status = results[category["id"]][target]["status"]
            if status == "measured":
                measured_by_target[target] += 1
            else:
                excluded_by_target[target] += 1
    lines = [
        "# G001 Cross-Language Benchmark Matrix Summary",
        "",
        f"- Generated: {generated_at}",
        f"- Categories: {len(categories)} across {len(catalog['domains'])} domains",
        f"- Targets: {', '.join(targets)}",
        f"- Rounds per measurement: {rounds} (warmup plus median across rotating target order)",
        f"- Measured applicable pairs: {total_measured}",
        f"- Declared not_applicable pairs with explicit reasons: {total_not_applicable}",
        "- Checksum parity: verified for every applicable pair across all targets and rounds",
        f"- Catalog SHA-256: `{document['catalog_sha256']}`",
        "",
        "## Coverage by Domain",
        "",
        "| Domain | Categories |",
        "|:---|---:|",
    ]
    for domain in catalog["domains"]:
        lines.append(f"| {domain} | {domain_counts[domain]} |")
    lines.extend([
        "",
        "## Pair Coverage by Target",
        "",
        "| Target | Measured | Not applicable |",
        "|:---|---:|---:|",
    ])
    for target in targets:
        lines.append(
            f"| {target} | {measured_by_target[target]} | {excluded_by_target[target]} |"
        )
    if ram_summary:
        lines.extend([
            "",
            "## Peak Resident Memory",
            "",
            "| Target | Batch Peak RSS (KiB median) | Startup Peak RSS (KiB) |",
            "|:---|---:|---:|",
        ])
        for target in targets:
            info = ram_summary.get(target, {})
            lines.append(
                f"| {target} | {info.get('batch_peak_rss_kb_median', 0)} | "
                f"{info.get('startup_peak_rss_kb', 0)} |"
            )
    lines.extend([
        "",
        "## Methodology",
        "",
        "- Every applicable target reads the same deterministic workload requests and emits",
        "  a checksum modulo 1000003 plus its own monotonic elapsed nanoseconds.",
        "- Each target executes one unmeasured warmup and one timed run per request per round,",
        "  rejects warmup/run checksum disagreement, and verifies final-state invariants.",
        "- The runner repeats rounds with rotated target order and takes the median timing.",
        "- External runtime probes measure complete target process startup and noop checksum",
        "  execution wall time in milliseconds; each round takes the median of nine probe",
        "  processes and the median across rounds is reported.",
        "- Startup peak RSS is measured directly from three target processes with the same CPU",
        "  affinity and no wrapper process, and the median is reported.",
        "- Any checksum mismatch, missing result, malformed line, or non-zero target exit fails",
        "  the runner and prevents publication of results.",
        "",
        "Full per-category and per-target data lives in `results.json` and `summary.csv`.",
        "",
    ])
    (output_dir / "summary.md").write_text("\n".join(lines), encoding="utf-8")


def run_matrix(rounds: int, output_dir: Path, skip_build: bool) -> int:
    audit = subprocess.run(
        [sys.executable, str(AUDIT_PATH)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=60,
    )
    if audit.returncode != 0:
        print(audit.stderr or audit.stdout, file=sys.stderr)
        return 1
    catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    targets: list[str] = catalog["targets"]
    if targets != TARGET_ORDER:
        print(f"[FAIL] benchmark matrix: target order mismatch: {targets}", file=sys.stderr)
        return 1
    categories = catalog["categories"]
    if not skip_build:
        try:
            build_targets()
        except Exception as exc:
            print(f"[FAIL] benchmark matrix: {exc}", file=sys.stderr)
            return 1
    commands = build_commands()
    batch_requests: dict[str, list[tuple[dict, str]]] = {target: [] for target in targets}
    for category in categories:
        if category["external"]:
            continue
        request = f"{category['op']} {category['n']} {category['seed']}"
        for target in category["targets"]:
            batch_requests[target].append((category, request))
    raw_batch: dict[str, dict[str, list[tuple[int, int]]]] = {
        target: {category["id"]: [] for category, _ in batch_requests[target]}
        for target in targets
    }
    raw_runtime: dict[str, dict[str, list[tuple[int, float]]]] = {
        target: {
            category["id"]: []
            for category in categories if category["external"]
        }
        for target in targets
    }
    raw_batch_rss: dict[str, list[int]] = {target: [] for target in targets}
    probe_rss: dict[str, int] = {target: 0 for target in targets}
    runtime_categories = [category for category in categories if category["external"]]
    try:
        for target in targets:
            run_probe(target, commands[target], 99, -1)
            probe_rss[target] = measure_probe_rss(target, commands[target], 99)
        for round_index in range(rounds):
            ordered = rotate(targets, round_index)
            for target in ordered:
                lines = [request for _, request in batch_requests[target]]
                parsed, rss_kb = run_batch(target, commands[target], lines, round_index)
                raw_batch_rss[target].append(rss_kb)
                for category, request in batch_requests[target]:
                    op, n_text, seed_text = request.split()
                    key = (op, int(n_text), int(seed_text))
                    raw_batch[target][category["id"]].append(parsed[key])
                for category in runtime_categories:
                    checksum, elapsed_ms = run_probe(
                        target, commands[target], category["seed"], round_index
                    )
                    raw_runtime[target][category["id"]].append((checksum, elapsed_ms))
    except Exception as exc:
        print(f"[FAIL] benchmark matrix: {exc}", file=sys.stderr)
        return 1
    results: dict[str, dict[str, dict]] = {}
    failures: list[str] = []
    for category in categories:
        cid = category["id"]
        results[cid] = {}
        measured_checksum: int | None = None
        measured_target: str | None = None
        for target in targets:
            if target in category["targets"]:
                if category["external"]:
                    samples = raw_runtime[target][cid]
                    if len(samples) != rounds:
                        failures.append(f"{cid}/{target}: expected {rounds} runtime samples, got {len(samples)}")
                        continue
                    checksums = {checksum for checksum, _ in samples}
                    if checksums != {0}:
                        failures.append(f"{cid}/{target}: expected checksum 0, got {sorted(checksums)}")
                        continue
                    times = [elapsed_ms for _, elapsed_ms in samples]
                    median_ms = statistics.median(times)
                    results[cid][target] = {
                        "status": "measured",
                        "value": round(median_ms, 4),
                        "unit": "ms",
                        "checksum": 0,
                        "median_ms": round(median_ms, 4),
                        "samples": [round(value, 4) for value in times],
                        "ram_peak_kb": int(probe_rss.get(target, 0)),
                    }
                else:
                    samples = raw_batch[target][cid]
                    if len(samples) != rounds:
                        failures.append(f"{cid}/{target}: expected {rounds} samples, got {len(samples)}")
                        continue
                    checksums = {checksum for checksum, _ in samples}
                    if len(checksums) != 1:
                        failures.append(f"{cid}/{target}: inconsistent round checksums {sorted(checksums)}")
                        continue
                    checksum = next(iter(checksums))
                    if measured_checksum is None:
                        measured_checksum = checksum
                        measured_target = target
                    elif checksum != measured_checksum:
                        failures.append(
                            f"{cid}: checksum mismatch {target}={checksum} vs "
                            f"{measured_target}={measured_checksum}"
                        )
                        continue
                    times_ns = [elapsed for _, elapsed in samples]
                    median_ns = int(round(statistics.median(times_ns)))
                    if median_ns <= 0:
                        median_ns = 1
                    ops_per_sec = category["ops"] * 1_000_000_000.0 / median_ns
                    rss_samples = [value for value in raw_batch_rss.get(target, []) if value > 0]
                    results[cid][target] = {
                        "status": "measured",
                        "value": round(ops_per_sec, 2),
                        "unit": "ops/sec",
                        "checksum": checksum,
                        "median_ns": median_ns,
                        "samples_ns": times_ns,
                        "ram_peak_kb": int(statistics.median(rss_samples)) if rss_samples else 0,
                    }
            elif target in category["excluded"]:
                results[cid][target] = {
                    "status": "not_applicable",
                    "reason": category["excluded"][target],
                }
            else:
                failures.append(f"{cid}/{target}: not declared applicable or excluded")
    if failures:
        for failure in failures[:50]:
            print(f"[FAIL] benchmark matrix: {failure}", file=sys.stderr)
        if len(failures) > 50:
            print(f"[FAIL] benchmark matrix: {len(failures) - 50} more failures", file=sys.stderr)
        return 1
    generated_at = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    write_outputs(output_dir, catalog, rounds, results, generated_at, raw_batch_rss, probe_rss)
    measured = sum(
        1 for cid in results for target in targets
        if results[cid][target]["status"] == "measured"
    )
    excluded = sum(
        1 for cid in results for target in targets
        if results[cid][target]["status"] == "not_applicable"
    )
    print(
        f"[PASS] benchmark matrix: {len(categories)} categories, "
        f"{len(targets)} targets, {rounds} rounds, {measured} measured pairs, "
        f"{excluded} not_applicable pairs, checksum parity verified"
    )
    print(f"[PASS] benchmark matrix outputs written to {output_dir}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Run the G001 cross-language benchmark matrix")
    parser.add_argument("--rounds", type=int, default=int(os.environ.get("BENCH_ROUNDS", "3")))
    parser.add_argument("--output-dir", default=str(DEFAULT_OUTPUT))
    parser.add_argument("--skip-build", action="store_true")
    args = parser.parse_args()
    if args.rounds < 1:
        print("[FAIL] benchmark matrix: rounds must be at least 1", file=sys.stderr)
        return 1
    return run_matrix(args.rounds, Path(args.output_dir).resolve(), args.skip_build)


if __name__ == "__main__":
    raise SystemExit(main())
