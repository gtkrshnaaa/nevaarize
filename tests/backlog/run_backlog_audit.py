#!/usr/bin/env python3
"""Verify the reconciled 245-case algorithm backlog and execute every target."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BACKLOG_DOC = ROOT / "todo" / "planned-uncompleted-work" / "UNPROVISIONED_ALGORITHM_CASES.md"
TODO_README = ROOT / "todo" / "README.md"
BACKLOG_README = ROOT / "todo" / "planned-uncompleted-work" / "README.md"
EXPECTED_CASES = 245

TASK_RE = re.compile(
    r"^- \[([ x])\] \*\*#(\d+)\*\* `([^`]+)`\n"
    r"  - \*\*Target File\*\*: `([^`]+)`",
    re.M,
)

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


def main() -> int:
    parser = argparse.ArgumentParser(description="Run algorithm backlog audit.")
    parser.add_argument(
        "--bin",
        default=str(ROOT / "bin" / "nevaarize"),
        help="Nevaarize release binary used to execute backlog targets",
    )
    args = parser.parse_args()

    if not BACKLOG_DOC.is_file():
        print(f"[FAIL] backlog document not found: {BACKLOG_DOC}")
        return 1

    backlog_text = BACKLOG_DOC.read_text(encoding="utf-8")
    matches = TASK_RE.findall(backlog_text)
    ids = [item[1] for item in matches]
    targets = [item[3] for item in matches]

    unique_ok = (
        len(matches) == EXPECTED_CASES
        and len(set(ids)) == EXPECTED_CASES
        and len(set(targets)) == EXPECTED_CASES
    )
    check(
        unique_ok,
        f"backlog lists {EXPECTED_CASES} unique algorithm cases and target files",
        f"entries={len(matches)} unique_ids={len(set(ids))} unique_targets={len(set(targets))}",
    )

    open_entries = len(re.findall(r"^- \[ \] \*\*#", backlog_text, re.M))
    completed_entries = sum(1 for item in matches if item[0] == "x")
    check(
        completed_entries == EXPECTED_CASES and open_entries == 0,
        f"all {EXPECTED_CASES} backlog checkboxes are marked complete",
        f"completed={completed_entries} open={open_entries}",
    )

    invalid_targets: list[str] = []
    missing_targets: list[str] = []
    for target in targets:
        path = Path(target)
        if path.is_absolute() or path.parts[:2] != ("examples", "richcodesample") or path.suffix != ".nva":
            invalid_targets.append(target)
        elif not (ROOT / path).is_file():
            missing_targets.append(target)
    check(
        not invalid_targets and not missing_targets,
        f"all {EXPECTED_CASES} backlog target files exist under examples/richcodesample",
        f"invalid={invalid_targets[:5]} missing={missing_targets[:5]}",
    )

    binary = Path(args.bin).resolve()
    failures: list[tuple[str, int, str]] = []
    if not binary.is_file():
        failures.append((str(binary), -1, "binary not found"))
    else:
        for target in targets:
            try:
                proc = subprocess.run(
                    [str(binary), str(ROOT / target)],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
            except subprocess.TimeoutExpired:
                failures.append((target, 124, "timeout after 60s"))
                continue
            combined = proc.stdout + proc.stderr
            if proc.returncode != 0 or "[FAIL]" in combined:
                failures.append((target, proc.returncode, combined[-300:].strip()))
    failure_detail = "; ".join(
        f"{target} rc={rc} output={output!r}" for target, rc, output in failures[:5]
    )
    check(
        not failures,
        f"all {EXPECTED_CASES} backlog targets execute cleanly with exit 0 and zero [FAIL] output",
        f"failures={len(failures)} {failure_detail}",
    )

    if not TODO_README.is_file() or not BACKLOG_README.is_file():
        docs_ok = False
        docs_detail = "todo README files missing"
    else:
        docs = {
            "todo/README.md": TODO_README.read_text(encoding="utf-8"),
            "planned-uncompleted-work/README.md": BACKLOG_README.read_text(encoding="utf-8"),
            "UNPROVISIONED_ALGORITHM_CASES.md": backlog_text,
        }
        docs_ok = re.search(
            r"Pending in This Backlog\**:\s*0\b",
            docs["planned-uncompleted-work/README.md"],
        ) is not None
        docs_detail = "backlog README missing zero-pending status"
        for name, text in docs.items():
            if chr(0x2014) in text:
                docs_ok = False
                docs_detail = f"{name} contains em dash"
                break
            if any(ord(ch) >= 0x1F000 for ch in text):
                docs_ok = False
                docs_detail = f"{name} contains emoji"
                break
    check(
        docs_ok,
        "todo backlog documentation is hygiene-clean and reports zero pending cases",
        docs_detail,
    )

    print("=" * 80)
    print(f"Summary: {passed}/{total} backlog checks passed (targets={len(targets)})")
    if passed == total:
        print(f"[PASS] backlog suite: {passed}/{total} checks passed ({len(targets)}/{EXPECTED_CASES} targets)")
        return 0
    print(f"[FAIL] backlog suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
