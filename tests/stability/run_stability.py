#!/usr/bin/env python3
"""Engine stability proof gate for Nevaarize.

Stability means the runtime engine itself does not fail on valid programs or on
handled user and resource errors. Every check classifies outcomes into:

- valid program success with marker and mode parity across execution engines
- clean user-error rejection with diagnostics and no crash/signal
- deterministic or catchable resource-limit failure
- sanitizer, stress-GC, differential, and regression cleanliness

Engine fault markers, signal exits, panics, sanitizer reports, GC invariant
violations, and JIT verifier failures fail the gate.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[2]
VALID = ROOT / "tests" / "stability" / "fixtures" / "valid"
INVALID = ROOT / "tests" / "stability" / "fixtures" / "invalid"
RESOURCE = ROOT / "tests" / "stability" / "fixtures" / "resource"
UNIVERSALITY = ROOT / "tests" / "adequacy" / "universality"
ADEQUACY_POSITIVE = ROOT / "tests" / "adequacy" / "positive"
HARDENING = ROOT / "tests" / "stability" / "fixtures" / "hardening"

VALID_MARKERS = {
    "01-core-semantics.nva": "[PASS] stability-core",
    "02-async-gc.nva": "[PASS] stability-async",
    "03-error-boundaries.nva": "[PASS] stability-errors",
    "04-gc-churn.nva": "[PASS] stability-gc",
    "05-stdlib-error-paths.nva": "[PASS] stability-stdlib-errors",
    "06-strings-json-buffer.nva": "[PASS] stability-serialization",
    "07-nested-await-progress.nva": "[PASS] stability-nested-await",
    "08-sharded-handles.nva": "[PASS] stability-sharded-handles",
}

HARDENING_MARKERS = {
    "01-malformed-values.nva": "[PASS] hardening-malformed-values",
    "02-malformed-handles.nva": "[PASS] hardening-malformed-handles",
    "03-invalid-states.nva": "[PASS] hardening-invalid-states",
}

INVALID_NEEDLES = {
    "01-undefined.nva": "Undefined variable",
    "02-syntax.nva": "error",
    "03-missing-import.nva": "not found",
    "04-uncaught-throw.nva": "user-fault-marker",
    "05-division-zero.nva": "Division by zero",
}

ENGINE_FAULT_MARKERS = (
    "AddressSanitizer",
    "LeakSanitizer",
    "UndefinedBehaviorSanitizer",
    "ThreadSanitizer",
    "[Nevaarize Core Panic]",
    "Fatal Runtime Error",
    "Fatal hardware trap",
    "Segmentation fault",
    "Bus error",
    "Illegal instruction",
    "GC invariant violation",
    "JIT verifier",
    "terminate called",
    "core dumped",
    "stack smashing detected",
    "free(): invalid",
    "malloc():",
    "double free",
    "corrupted size",
)

ASAN_ENV = {"ASAN_OPTIONS": "quarantine_size_mb=16:detect_leaks=1"}
STRESS_ENV = {"NEVAARIZE_GC_VERIFY": "1"}


class Result(NamedTuple):
    rc: int
    out: str
    err: str
    timed_out: bool


def run(
    command: list[str],
    env_extra: dict[str, str] | None = None,
    timeout: int = 120,
) -> Result:
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    try:
        proc = subprocess.run(
            command,
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return Result(124, "", "timeout", True)
    return Result(proc.returncode, proc.stdout, proc.stderr, False)


def fault_detail(result: Result) -> str:
    if result.timed_out:
        return "timed out"
    combined = result.out + "\n" + result.err
    for marker in ENGINE_FAULT_MARKERS:
        if marker in combined:
            return f"engine fault marker: {marker}"
    if result.rc < 0:
        return f"terminated by signal {-result.rc}"
    if result.rc >= 128:
        return f"shell-style signal exit {result.rc}"
    return ""


def add(results: list[tuple[str, bool, str]], name: str, ok: bool, detail: str = "") -> None:
    results.append((name, bool(ok), detail))


def tail(result: Result, limit: int = 240) -> str:
    combined = (result.out + "\n" + result.err).strip().replace("\n", " | ")
    return combined[-limit:]


def marker_for(script: Path) -> str:
    return VALID_MARKERS[script.name]


def check_zero_exit_marker(
    results: list[tuple[str, bool, str]],
    label: str,
    command: list[str],
    marker: str,
    env_extra: dict[str, str] | None = None,
    timeout: int = 120,
) -> None:
    result = run(command, env_extra=env_extra, timeout=timeout)
    fault = fault_detail(result)
    combined = result.out + "\n" + result.err
    ok = fault == "" and result.rc == 0 and marker in result.out and "[FAIL]" not in combined
    detail = fault
    if not ok and not detail:
        detail = f"exit={result.rc} output={tail(result)}"
    add(results, label, ok, detail)


def cluster_valid_parity(binary: Path) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    for script in sorted(VALID.glob("*.nva")):
        marker = marker_for(script)
        outputs: list[str] = []
        for mode in (None, "--jit-no-opt", "--eval-oracle"):
            label = mode or "jit"
            command = [str(binary)]
            if mode:
                command.append(mode)
            command.append(str(script))
            result = run(command, timeout=120)
            fault = fault_detail(result)
            combined = result.out + "\n" + result.err
            ok = fault == "" and result.rc == 0 and marker in result.out and "[FAIL]" not in combined
            detail = fault or ("" if ok else f"exit={result.rc} output={tail(result)}")
            add(results, f"{script.name} {label}", ok, detail)
            if result.rc == 0:
                outputs.append(result.out)
        parity = len(outputs) == 3 and outputs[0] == outputs[1] == outputs[2]
        add(results, f"{script.name} three-mode parity", parity,
            "" if parity else "stdout differed across jit/no-opt/eval-oracle")
        check_zero_exit_marker(
            results,
            f"{script.name} --verify-jit",
            [str(binary), "--verify-jit", str(script)],
            "[PASS] verify-jit: optimized, no-opt, and reference evaluator agree",
        )

    for script in sorted(UNIVERSALITY.glob("*.nva")):
        marker = "[PASS] " + ("rule110" if "rule110" in script.name else "brainfuck")
        outputs = []
        for mode in (None, "--jit-no-opt", "--eval-oracle"):
            label = mode or "jit"
            command = [str(binary)]
            if mode:
                command.append(mode)
            command.append(str(script))
            result = run(command, timeout=120)
            fault = fault_detail(result)
            combined = result.out + "\n" + result.err
            ok = fault == "" and result.rc == 0 and marker in result.out and "[FAIL]" not in combined
            detail = fault or ("" if ok else f"exit={result.rc} output={tail(result)}")
            add(results, f"universality {script.name} {label}", ok, detail)
            if result.rc == 0:
                outputs.append(result.out)
        parity = len(outputs) == 3 and outputs[0] == outputs[1] == outputs[2]
        add(results, f"universality {script.name} three-mode parity", parity,
            "" if parity else "stdout differed across execution modes")
    return results


def cluster_user_error_isolation(
    release_bin: Path,
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    configurations = (
        ("release", release_bin, {}),
        ("stress-gc", stress_bin, STRESS_ENV),
        ("asan", asan_bin, ASAN_ENV),
        ("ubsan", ubsan_bin, {}),
    )
    for script in sorted(INVALID.glob("*.nva")):
        needle = INVALID_NEEDLES[script.name]
        for label, binary, env_extra in configurations:
            result = run([str(binary), str(script)], env_extra=env_extra, timeout=30)
            fault = fault_detail(result)
            combined = result.out + "\n" + result.err
            clean_user_error = 0 < result.rc < 128
            ok = fault == "" and clean_user_error and needle in combined
            detail = fault
            if not ok and not detail:
                detail = f"exit={result.rc} missing={needle!r} output={tail(result)}"
            add(results, f"invalid {script.name} {label}", ok, detail)
    return results


def cluster_resource_contract(
    release_bin: Path,
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    configurations = (
        ("release", release_bin, {}),
        ("stress-gc", stress_bin, STRESS_ENV),
        ("asan", asan_bin, ASAN_ENV),
        ("ubsan", ubsan_bin, {}),
    )

    oom_script = RESOURCE / "01-oom-catch.nva"
    for label, binary, extra_env in configurations:
        env = {"NEVAARIZE_MAX_MEMORY_BYTES": "786432", **extra_env}
        check_zero_exit_marker(
            results,
            f"catchable OOM {label}",
            [str(binary), str(oom_script)],
            "[PASS] stability-resource-catch",
            env,
            timeout=60,
        )
    check_zero_exit_marker(
        results,
        "catchable OOM jit-no-opt",
        [str(release_bin), "--jit-no-opt", str(oom_script)],
        "[PASS] stability-resource-catch",
        {"NEVAARIZE_MAX_MEMORY_BYTES": "786432"},
        timeout=60,
    )

    liveness_script = RESOURCE / "02-low-memory-liveness.nva"
    for label, binary, extra_env in configurations:
        env = {"NEVAARIZE_MAX_MEMORY_BYTES": "262144", **extra_env}
        check_zero_exit_marker(
            results,
            f"low-memory liveness {label}",
            [str(binary), str(liveness_script)],
            "TEMP_OK 40",
            env,
            timeout=60,
        )
    check_zero_exit_marker(
        results,
        "low-memory liveness jit-no-opt",
        [str(release_bin), "--jit-no-opt", str(liveness_script)],
        "TEMP_OK 40",
        {"NEVAARIZE_MAX_MEMORY_BYTES": "262144"},
        timeout=60,
    )

    failure_release = run(
        [sys.executable, "tests/adversarial/run_failure_injection.py",
         "--bin", str(release_bin), "--stress-bin", str(stress_bin)],
        timeout=120,
    )
    failure_release_fault = fault_detail(failure_release)
    add(results, "failure injection release and stress-GC",
        failure_release_fault == "" and failure_release.rc == 0 and
        "10/10 checks passed" in failure_release.out,
        failure_release_fault or ("" if failure_release.rc == 0 else tail(failure_release)))

    failure_asan = run(
        [sys.executable, "tests/adversarial/run_failure_injection.py", "--bin", str(asan_bin)],
        timeout=120,
    )
    failure_asan_fault = fault_detail(failure_asan)
    add(results, "failure injection asan",
        failure_asan_fault == "" and failure_asan.rc == 0 and
        "4/4 checks passed" in failure_asan.out,
        failure_asan_fault or ("" if failure_asan.rc == 0 else tail(failure_asan)))

    parser_limit = run(
        [str(release_bin), str(ADEQUACY_POSITIVE / "09-parser-depth.nva")],
        env_extra={"NEVAARIZE_MAX_PARSE_DEPTH": "32"},
        timeout=60,
    )
    add(results, "parser depth limit rejects cleanly",
        fault_detail(parser_limit) == "" and 0 < parser_limit.rc < 128 and
        "Maximum expression nesting depth exceeded" in (parser_limit.out + parser_limit.err),
        fault_detail(parser_limit) or f"exit={parser_limit.rc}")

    for name, env_extra, marker in (
        ("10-json-limits.nva", {}, "[PASS] jsonLimits"),
        ("11-buffer-limits.nva",
         {"NEVAARIZE_BUFFER_MAX_BYTES": "64", "NEVAARIZE_BUFFER_MAX_TOTAL_BYTES": "96"},
         "[PASS] bufferLimits"),
        ("12-handle-limits.nva", {"NEVAARIZE_MAX_HANDLES": "4"}, "[PASS] handleLimits"),
        ("14-oom-budget.nva", {"NEVAARIZE_MAX_MEMORY_BYTES": "4194304"}, "[PASS] oomBudget"),
    ):
        check_zero_exit_marker(
            results,
            f"policy fixture {name}",
            [str(release_bin), str(ADEQUACY_POSITIVE / name)],
            marker,
            env_extra,
            timeout=120,
        )

    depth_wrong = run(
        [str(release_bin), str(ADEQUACY_POSITIVE / "13-recursion-depth.nva")],
        env_extra={"NEVAARIZE_MAX_CALL_DEPTH": "10"},
        timeout=60,
    )
    add(results, "call depth limit rejects cleanly",
        fault_detail(depth_wrong) == "" and 0 < depth_wrong.rc < 128 and
        "Maximum call stack depth exceeded" in (depth_wrong.out + depth_wrong.err),
        fault_detail(depth_wrong) or f"exit={depth_wrong.rc}")
    return results


def cluster_fail_closed_hardening(
    release_bin: Path,
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    configurations = (
        ("release", release_bin, {}),
        ("stress-gc", stress_bin, STRESS_ENV),
        ("asan", asan_bin, ASAN_ENV),
        ("ubsan", ubsan_bin, {}),
    )
    for script in sorted(HARDENING.glob("*.nva")):
        marker = HARDENING_MARKERS[script.name]
        release_stdout = ""
        for label, binary, env_extra in configurations:
            result = run([str(binary), str(script)], env_extra=env_extra, timeout=60)
            fault = fault_detail(result)
            combined = result.out + "\n" + result.err
            ok = (fault == "" and result.rc == 0 and marker in result.out
                  and "[FAIL]" not in combined)
            detail = fault or ("" if ok else f"exit={result.rc} output={tail(result)}")
            add(results, f"hardening {script.name} {label}", ok, detail)
            if label == "release":
                release_stdout = result.out
        noopt = run([str(release_bin), "--jit-no-opt", str(script)], timeout=60)
        noopt_fault = fault_detail(noopt)
        noopt_ok = (noopt_fault == "" and noopt.rc == 0 and marker in noopt.out
                    and "[FAIL]" not in (noopt.out + noopt.err) and noopt.out == release_stdout)
        add(results, f"hardening {script.name} jit-no-opt parity", noopt_ok,
            noopt_fault or ("" if noopt_ok else f"exit={noopt.rc} output={tail(noopt)}"))
    return results


def cluster_stress_and_sanitizers(
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    configurations = (
        ("stress-gc", stress_bin, STRESS_ENV),
        ("asan", asan_bin, ASAN_ENV),
        ("ubsan", ubsan_bin, {}),
    )
    for script in sorted(VALID.glob("*.nva")):
        marker = marker_for(script)
        for label, binary, env_extra in configurations:
            check_zero_exit_marker(
                results,
                f"{script.name} {label}",
                [str(binary), str(script)],
                marker,
                env_extra,
                timeout=120,
            )
    return results


def cluster_fault_injection(
    binary: Path,
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
    max_index: int,
) -> list[tuple[str, bool, str]]:
    result = run(
        [sys.executable, str(ROOT / "tests/stability/run_fault_injection.py"),
         "--bin", str(binary), "--stress-bin", str(stress_bin),
         "--asan-bin", str(asan_bin), "--ubsan-bin", str(ubsan_bin),
         "--max-index", str(max_index)],
        timeout=300,
    )
    fault = fault_detail(result)
    ok = fault == "" and result.rc == 0 and "[PASS] allocation fault injection" in result.out
    return [("deterministic allocation failure sweep", ok,
             fault or ("" if ok else tail(result)))]


def cluster_grammar_matrix(
    release_bin: Path,
    stress_bin: Path,
    asan_bin: Path,
    ubsan_bin: Path,
) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    configurations = (
        ("release", release_bin, {}),
        ("stress-gc", stress_bin, STRESS_ENV),
        ("asan", asan_bin, ASAN_ENV),
        ("ubsan", ubsan_bin, {}),
    )
    for label, binary, env_extra in configurations:
        command = [sys.executable, "tests/fuzz/run_grammar_matrix.py", "--bin", str(binary)]
        if label in ("asan", "ubsan"):
            command.extend(["--modes", "jit,no-opt"])
        result = run(command, env_extra=env_extra, timeout=180)
        fault = fault_detail(result)
        ok = fault == "" and result.rc == 0 and "[PASS] grammar matrix" in result.out
        add(results, f"full-grammar matrix {label}", ok,
            fault or ("" if ok else f"exit={result.rc} output={tail(result)}"))
    return results


def cluster_soak(
    release_bin: Path,
    stress_bin: Path,
    asan_bin: Path,
) -> list[tuple[str, bool, str]]:
    result = run(
        [sys.executable, "tests/stability/run_soak.py",
         "--bin", str(release_bin), "--stress-bin", str(stress_bin),
         "--asan-bin", str(asan_bin)],
        timeout=300,
    )
    fault = fault_detail(result)
    ok = fault == "" and result.rc == 0 and "[PASS] bounded memory soak" in result.out
    return [("bounded memory mixed-lifetime soak", ok,
             fault or ("" if ok else f"exit={result.rc} output={tail(result)}"))]


def cluster_differential(binary: Path, count: int) -> list[tuple[str, bool, str]]:
    result = run(
        [sys.executable, "tests/differential/diff_runner.py",
         "--bin", str(binary), "--check-no-opt", "--check-eval-oracle",
         "--check-ir-opt", "--count", str(count), "--seed", "2026"],
        timeout=300,
    )
    fault = fault_detail(result)
    ok = fault == "" and result.rc == 0 and "failures=0" in result.out
    return [("seeded differential parity", ok,
             fault or ("" if ok else f"exit={result.rc} output={tail(result)}"))]


def cluster_regression(binary: Path) -> list[tuple[str, bool, str]]:
    results: list[tuple[str, bool, str]] = []
    suites = run(
        [sys.executable, "tests/runner.py", "--bin", str(binary),
         "--suite", "golden", "--suite", "negative", "--suite", "torture"],
        timeout=180,
    )
    fault = fault_detail(suites)
    add(results, "golden/negative/torture baseline suites",
        fault == "" and suites.rc == 0 and "0 failed." in suites.out,
        fault or ("" if suites.rc == 0 else tail(suites)))

    backend = run(
        [sys.executable, "tests/backend/run_backend_tests.py", "--bin", str(binary)],
        timeout=180,
    )
    backend_fault = fault_detail(backend)
    add(results, "HTTP backend hardening suite",
        backend_fault == "" and backend.rc == 0 and
        "checks passed" in backend.out and "[FAIL]" not in backend.out,
        backend_fault or ("" if backend.rc == 0 else tail(backend)))
    return results


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize engine stability proof gate")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--stress-bin", default="./bin/nevaarize-stress-gc")
    parser.add_argument("--asan-bin", default="./bin/nevaarize-asan")
    parser.add_argument("--ubsan-bin", default="./bin/nevaarize-ubsan")
    parser.add_argument("--diff-count", type=int, default=250)
    parser.add_argument("--fault-max-index", type=int, default=32)
    args = parser.parse_args()

    def resolve(path: str) -> Path:
        candidate = Path(path)
        if not candidate.is_absolute():
            candidate = ROOT / candidate
        return candidate

    binary = resolve(args.bin)
    stress_bin = resolve(args.stress_bin)
    asan_bin = resolve(args.asan_bin)
    ubsan_bin = resolve(args.ubsan_bin)
    missing = [str(path) for path in (binary, stress_bin, asan_bin, ubsan_bin)
               if not path.exists()]
    if missing:
        print(f"[x] Stability binaries missing: {', '.join(missing)}", file=sys.stderr)
        return 1

    clusters = (
        ("valid-semantic-parity", lambda: cluster_valid_parity(binary)),
        ("user-error-isolation",
         lambda: cluster_user_error_isolation(binary, stress_bin, asan_bin, ubsan_bin)),
        ("resource-contract",
         lambda: cluster_resource_contract(binary, stress_bin, asan_bin, ubsan_bin)),
        ("stress-and-sanitizers",
         lambda: cluster_stress_and_sanitizers(stress_bin, asan_bin, ubsan_bin)),
        ("fail-closed-hardening",
         lambda: cluster_fail_closed_hardening(binary, stress_bin, asan_bin, ubsan_bin)),
        ("allocation-fault-injection",
         lambda: cluster_fault_injection(binary, stress_bin, asan_bin, ubsan_bin,
                                         args.fault_max_index)),
        ("full-grammar-matrix",
         lambda: cluster_grammar_matrix(binary, stress_bin, asan_bin, ubsan_bin)),
        ("bounded-soak-and-memory",
         lambda: cluster_soak(binary, stress_bin, asan_bin)),
        ("differential-parity", lambda: cluster_differential(binary, args.diff_count)),
        ("regression-and-backend", lambda: cluster_regression(binary)),
    )

    total = 0
    passed = 0
    all_ok = True
    for name, runner in clusters:
        results = runner()
        cluster_passed = sum(1 for _, ok, _ in results if ok)
        cluster_ok = cluster_passed == len(results)
        all_ok = all_ok and cluster_ok
        total += len(results)
        passed += cluster_passed
        label = "PASS" if cluster_ok else "FAIL"
        print(f"[{label}] stability cluster: {name}: {cluster_passed}/{len(results)} checks")
        for check_name, ok, detail in results:
            if not ok:
                print(f"       [x] {check_name}: {detail}")

    print("================================================================================")
    print(f"Engine stability: {passed}/{total} checks passed")
    if not all_ok:
        return 1
    print("[PASS] Engine stability contract verified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
