#!/usr/bin/env python3
"""Verify monotonic capability masks and hardened child-process contracts."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODES = (([], "jit"), (["--jit-no-opt"], "no-opt"), (["--eval-oracle"], "eval"))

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


def run_parity(binary: Path, name: str, script: Path, marker: str,
               env_extra: dict[str, str] | None = None) -> None:
    outputs: list[str] = []
    failures: list[str] = []
    for flags, mode_name in MODES:
        env = dict(os.environ)
        env.pop("NEVAARIZE_CAPABILITY_MASK", None)
        env.pop("NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL", None)
        if env_extra:
            env.update(env_extra)
        try:
            proc = subprocess.run(
                [str(binary), *flags, str(script)],
                cwd=ROOT,
                env=env,
                capture_output=True,
                text=True,
                timeout=30,
            )
        except subprocess.TimeoutExpired:
            failures.append(f"{mode_name}: timeout")
            continue
        combined = proc.stdout + proc.stderr
        if proc.returncode != 0 or marker not in proc.stdout or "[FAIL]" in combined:
            failures.append(
                f"{mode_name}: rc={proc.returncode} stdout={proc.stdout[-240:]!r} stderr={proc.stderr[-240:]!r}"
            )
        outputs.append(proc.stdout)
    parity_ok = len(outputs) == len(MODES) and len(set(outputs)) == 1
    if not parity_ok and not failures:
        failures.append("stdout diverged across execution modes")
    check(
        not failures,
        name,
        "; ".join(failures[:3]),
    )


def documentation_checks() -> None:
    harness_doc = (ROOT / "docs" / "stdlib" / "harness.md").read_text(encoding="utf-8")
    orchestrator_doc = (ROOT / "docs" / "stdlib" / "orchestrator.md").read_text(encoding="utf-8")
    backend_doc = (ROOT / "docs" / "internals" / "backend-guide.md").read_text(encoding="utf-8")
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    docs_ok = (
        "monotonic" in harness_doc.lower()
        and "setCapabilities(handle, mask)" in orchestrator_doc
        and "monotonic" in backend_doc.lower()
        and "process sandbox" in backend_doc.lower()
        and "monotonic" in readme.lower()
    )
    check(
        docs_ok,
        "documentation describes monotonic capability and process sandbox contract",
        "missing capability/sandbox contract markers",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize sandbox contract tests.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    sandbox = ROOT / "tests" / "sandbox"
    run_parity(
        binary,
        "monotonic capability mask cannot re-enable dropped bits",
        ROOT / "tests" / "harness" / "capabilityTest.nva",
        "[PASS] capabilityTest",
        {"NEVAARIZE_TEST_ENV": "ok"},
    )
    run_parity(
        binary,
        "startup capability mask restricts initial process capabilities",
        ROOT / "tests" / "harness" / "capabilityStartupTest.nva",
        "[PASS] capabilityStartupTest",
        {"NEVAARIZE_CAPABILITY_MASK": "1", "NEVAARIZE_TEST_ENV": "ok"},
    )
    run_parity(
        binary,
        "worker scrubs env, preserves PATH, sets no_new_privs, and inherits mask",
        sandbox / "workerParent.nva",
        "[PASS] workerSandboxParent",
        {"NEVAARIZE_CAPABILITY_MASK": "9", "NVA_PARENT_SECRET": "topsecret"},
    )
    run_parity(
        binary,
        "orchestrator scrubs env, applies per-job mask, and enforces rlimits",
        sandbox / "orchestratorProbe.nva",
        "[PASS] orchestratorSandboxProbe",
        {"NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL": "1"},
    )
    run_parity(
        binary,
        "orchestrator child cannot raise inherited capability mask",
        ROOT / "tests" / "orchestrator" / "fixtures" / "capabilities.nva",
        "[PASS] orchestrator-capabilities-done",
        {"NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL": "1"},
    )
    run_parity(
        binary,
        "orchestrator per-job mask cannot exceed parent startup mask",
        sandbox / "subsetMask.nva",
        "[PASS] subsetMask",
        {
            "NEVAARIZE_CAPABILITY_MASK": "3",
            "NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL": "1",
        },
    )
    run_parity(
        binary,
        "orchestrator blocks external executables unless explicitly opted in",
        sandbox / "orchestratorBoundary.nva",
        "[PASS] orchestratorExternalBoundary",
    )
    run_parity(
        binary,
        "system.runProcess scrubs environment and sets no_new_privs",
        sandbox / "runProcessProbe.nva",
        "[PASS] runProcessSandboxProbe",
    )
    documentation_checks()

    print("=" * 80)
    print(f"Summary: {passed}/{total} sandbox checks passed")
    if passed == total:
        print(f"[PASS] sandbox suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] sandbox suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
