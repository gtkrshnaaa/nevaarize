#!/usr/bin/env python3
"""Self-tests for the persistent goals audit."""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
AUDIT = ROOT / "tests" / "goals" / "audit_goals.py"
FIXTURES = ROOT / "tests" / "goals" / "fixtures"
sys.path.insert(0, str(AUDIT.parent))
import audit_goals  # noqa: E402
from audit_goals import parse_frontmatter  # noqa: E402


def run_audit(root: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(AUDIT), "--root", str(root)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=30,
    )


def make_root(tmp: Path, fixture_name: str, *, index_status: str | None = None,
              reverse_timeline: bool = False) -> Path:
    text = (FIXTURES / fixture_name).read_text(encoding="utf-8")
    meta, body = parse_frontmatter(text)
    if reverse_timeline:
        lines = body.splitlines()
        for index, line in enumerate(lines):
            if line.startswith("## Timeline"):
                entries = [entry for entry in lines[index + 1:] if entry.startswith("- ")]
                entries.reverse()
                lines[index + 1:] = entries
                break
        body = "\n".join(lines)
        text = (FIXTURES / fixture_name).read_text(encoding="utf-8").split("---", 2)[1]
        text = f"---{text}---\n" + body
    (tmp / "goals").mkdir(parents=True)
    (tmp / "tasks").mkdir()
    (tmp / "goals" / "README.md").write_text("# Goals\n", encoding="utf-8")
    filename = f"{meta['id']}-fixture.md"
    (tmp / "goals" / filename).write_text(text, encoding="utf-8")
    (tmp / "tasks" / "206-fixture-task.md").write_text("fixture task\n", encoding="utf-8")
    status = index_status or meta["status"]
    index = (
        "# Goals Index\n\n"
        "| ID | Title | Status | Created | Achieved | Last verified | Task | Verify |\n"
        "|:---|:---|:---|:---|:---|:---|:---|:---|\n"
        f"| {meta['id']} | {meta['title']} | {status} | {meta['created_at']} | "
        f"{meta['achieved_at']} | {meta['last_verified_at']} | {meta['task']} | "
        f"`{meta['verify']}` |\n"
    )
    (tmp / "goals" / "INDEX.md").write_text(index, encoding="utf-8")
    return tmp


def main() -> int:
    failures: list[str] = []
    checks = 0

    actual = run_audit(ROOT)
    checks += 1
    if actual.returncode != 0 or "[PASS] goals audit" not in actual.stdout:
        failures.append(f"repository goals audit failed: {actual.stdout} {actual.stderr}")

    with tempfile.TemporaryDirectory(prefix="nva-goals-test-") as tmp_dir:
        tmp = Path(tmp_dir)
        cases = (
            ("valid_goal.md", None, False, 0),
            ("invalid_missing_evidence.md", None, False, 1),
            ("invalid_regression_without_task.md", None, False, 1),
            ("valid_goal.md", "active", False, 1),
            ("valid_goal.md", None, True, 1),
        )
        for index, (fixture, status_override, reverse, expected) in enumerate(cases):
            root = tmp / f"case-{index}"
            make_root(root, fixture, index_status=status_override, reverse_timeline=reverse)
            proc = run_audit(root)
            checks += 1
            if (proc.returncode == 0) != (expected == 0):
                failures.append(
                    f"fixture {fixture} status={status_override} reverse={reverse}: "
                    f"rc={proc.returncode} expected={expected} stdout={proc.stdout} stderr={proc.stderr}"
                )
            elif expected != 0 and "[FAIL] goals audit" not in proc.stderr:
                failures.append(f"fixture {fixture}: missing failure diagnostic")

        valid_root = make_root(tmp / "append", "valid_goal.md")
        goal_file = valid_root / "goals" / "G900-fixture.md"
        original_entry = "- 2026-12-21T10:00:00+07:00: achieved and verified."
        replaced_entry = "- 2026-12-21T10:00:00+07:00: replaced history entry."
        if shutil.which("git") is not None:
            subprocess.run(["git", "init", "-q"], cwd=valid_root, check=True)
            subprocess.run(["git", "config", "user.email", "test@example.com"], cwd=valid_root, check=True)
            subprocess.run(["git", "config", "user.name", "Test"], cwd=valid_root, check=True)
            subprocess.run(["git", "add", "goals", "tasks"], cwd=valid_root, check=True)
            subprocess.run(["git", "commit", "-q", "-m", "initial"], cwd=valid_root, check=True)
            text = goal_file.read_text(encoding="utf-8").replace(original_entry, replaced_entry)
            goal_file.write_text(text, encoding="utf-8")
            proc = run_audit(valid_root)
            checks += 1
            if proc.returncode == 0 or "append-only" not in proc.stderr:
                failures.append(f"append-only check failed: rc={proc.returncode} stderr={proc.stderr}")
        else:
            text = goal_file.read_text(encoding="utf-8").replace(original_entry, replaced_entry)
            goal_file.write_text(text, encoding="utf-8")
            original = audit_goals.git_head_timeline
            audit_goals.git_head_timeline = lambda root, path: [
                "2026-12-20T09:00:00+07:00: goal created for audit fixture.",
                "2026-12-21T10:00:00+07:00: achieved and verified.",
            ]
            try:
                errors, _ = audit_goals.validate_goal(goal_file, valid_root)
            finally:
                audit_goals.git_head_timeline = original
            checks += 1
            if not any("append-only" in error for error in errors):
                failures.append(f"append-only unit check failed: errors={errors}")

    if failures:
        for failure in failures:
            print(f"[FAIL] goals self-test: {failure}", file=sys.stderr)
        return 1
    print(f"[PASS] goals self-test: {checks}/{checks} fixture and repository checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
