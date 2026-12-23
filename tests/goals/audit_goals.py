#!/usr/bin/env python3
"""Audit persistent goals metadata, timelines, evidence, and INDEX parity."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ALLOWED_STATUSES = {"planned", "active", "achieved", "regressed", "repairing", "retired"}
ALLOWED_PRIORITIES = {"critical", "high", "medium", "low"}
REQUIRED_KEYS = (
    "id", "title", "status", "priority", "created_at", "achieved_at",
    "last_verified_at", "verify", "task",
)
GOAL_FILE_RE = re.compile(r"^(G\d{3})-[a-z0-9-]+\.md$")
ID_RE = re.compile(r"^G\d{3}$")


def parse_frontmatter(text: str) -> tuple[dict[str, str], str]:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        raise ValueError("missing opening frontmatter delimiter")
    end = None
    for index in range(1, len(lines)):
        if lines[index].strip() == "---":
            end = index
            break
    if end is None:
        raise ValueError("missing closing frontmatter delimiter")
    data: dict[str, str] = {}
    for line in lines[1:end]:
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if ":" not in line:
            raise ValueError(f"invalid frontmatter line: {line!r}")
        key, value = line.split(":", 1)
        key = key.strip()
        value = value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
            value = value[1:-1]
        if key in data:
            raise ValueError(f"duplicate frontmatter key: {key}")
        data[key] = value
    return data, "\n".join(lines[end + 1:])


def parse_timestamp(value: str, label: str) -> datetime:
    if value == "null" or not value:
        raise ValueError(f"{label} must be a timestamp")
    try:
        parsed = datetime.fromisoformat(value)
    except ValueError as exc:
        raise ValueError(f"{label} is not ISO 8601: {value}") from exc
    if parsed.tzinfo is None:
        raise ValueError(f"{label} must include timezone offset: {value}")
    return parsed


def parse_timeline(body: str) -> list[str]:
    lines = body.splitlines()
    start = None
    for index, line in enumerate(lines):
        if line.strip() == "## Timeline":
            start = index + 1
            break
    if start is None:
        raise ValueError("missing ## Timeline section")
    entries: list[str] = []
    for line in lines[start:]:
        if line.startswith("## "):
            break
        if not line.strip():
            continue
        if not line.startswith("- "):
            raise ValueError(f"invalid Timeline line: {line!r}")
        entry = line[2:].strip()
        if ": " not in entry:
            raise ValueError(f"Timeline entry missing timestamp separator: {line!r}")
        timestamp, message = entry.split(": ", 1)
        parse_timestamp(timestamp, "timeline timestamp")
        if not message.strip():
            raise ValueError(f"Timeline entry missing message: {line!r}")
        entries.append(entry)
    if not entries:
        raise ValueError("Timeline must contain at least one entry")
    parsed = [datetime.fromisoformat(entry.split(": ", 1)[0]) for entry in entries]
    for previous, current in zip(parsed, parsed[1:]):
        if current < previous:
            raise ValueError("Timeline timestamps must be nondecreasing")
    return entries


def section_text(body: str, heading: str) -> str:
    lines = body.splitlines()
    start = None
    for index, line in enumerate(lines):
        if line.strip() == heading:
            start = index + 1
            break
    if start is None:
        return ""
    collected: list[str] = []
    for line in lines[start:]:
        if line.startswith("## "):
            break
        collected.append(line)
    return "\n".join(collected)


def git_head_timeline(root: Path, path: Path) -> list[str] | None:
    if not (root / ".git").exists():
        return None
    rel = path.relative_to(root).as_posix()
    try:
        proc = subprocess.run(
            ["git", "show", f"HEAD:{rel}"],
            cwd=root,
            capture_output=True,
            text=True,
            timeout=10,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if proc.returncode != 0:
        return None
    try:
        _, body = parse_frontmatter(proc.stdout)
        return parse_timeline(body)
    except ValueError:
        return None


def validate_goal(path: Path, root: Path) -> tuple[list[str], dict[str, str] | None]:
    errors: list[str] = []
    rel = path.relative_to(root).as_posix()
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as exc:
        return [f"{rel}: cannot read file: {exc}"], None
    for char in text:
        code = ord(char)
        if char == "\u2014" or 0x1F300 <= code <= 0x1FAFF or 0x2600 <= code <= 0x27BF:
            errors.append(f"{rel}: forbidden em dash or emoji-like code point U+{code:04X}")
            break
    try:
        meta, body = parse_frontmatter(text)
    except ValueError as exc:
        return errors + [f"{rel}: {exc}"], None
    for key in REQUIRED_KEYS:
        if key not in meta:
            errors.append(f"{rel}: missing frontmatter key {key}")
    goal_id = meta.get("id", "")
    if not ID_RE.match(goal_id):
        errors.append(f"{rel}: invalid goal id {goal_id!r}")
    match = GOAL_FILE_RE.match(path.name)
    if not match:
        errors.append(f"{rel}: filename must match G<digits>-<slug>.md")
    elif goal_id and match.group(1) != goal_id:
        errors.append(f"{rel}: filename id {match.group(1)} does not match frontmatter id {goal_id}")
    title = meta.get("title", "")
    if not title.strip():
        errors.append(f"{rel}: title must not be empty")
    status = meta.get("status", "")
    if status not in ALLOWED_STATUSES:
        errors.append(f"{rel}: invalid status {status!r}")
    priority = meta.get("priority", "")
    if priority not in ALLOWED_PRIORITIES:
        errors.append(f"{rel}: invalid priority {priority!r}")
    if not meta.get("verify", "").strip():
        errors.append(f"{rel}: verify command must not be empty")

    created = achieved = last_verified = None
    for key in ("created_at", "achieved_at", "last_verified_at"):
        value = meta.get(key, "")
        if value == "null":
            continue
        try:
            parsed = parse_timestamp(value, key)
        except ValueError as exc:
            errors.append(f"{rel}: {exc}")
            continue
        if key == "created_at":
            created = parsed
        elif key == "achieved_at":
            achieved = parsed
        else:
            last_verified = parsed
        if created is not None and parsed < created:
            errors.append(f"{rel}: {key} is earlier than created_at")
    if created is None and meta.get("created_at") != "null":
        errors.append(f"{rel}: created_at must be a valid timestamp")
    if achieved is not None and last_verified is not None and last_verified < achieved:
        errors.append(f"{rel}: last_verified_at is earlier than achieved_at")
    if status in ("achieved", "regressed", "repairing"):
        if meta.get("achieved_at", "null") == "null":
            errors.append(f"{rel}: status {status} requires achieved_at")
        if meta.get("last_verified_at", "null") == "null":
            errors.append(f"{rel}: status {status} requires last_verified_at")
    if status == "achieved":
        evidence = section_text(body, "## Verification Evidence")
        for marker in ("Command:", "Commit:", "Result:", "Task:"):
            if marker not in evidence:
                errors.append(f"{rel}: achieved goal evidence missing {marker}")
    if status in ("regressed", "repairing"):
        evidence = section_text(body, "## Verification Evidence")
        if "Command:" not in evidence or "Result:" not in evidence:
            errors.append(f"{rel}: {status} goal requires failure evidence with Command and Result")

    try:
        entries = parse_timeline(body)
    except ValueError as exc:
        errors.append(f"{rel}: {exc}")
        entries = []
    if status in ("regressed", "repairing"):
        joined = " ".join(entries).lower()
        if "regress" not in joined and "repair" not in joined:
            errors.append(f"{rel}: {status} goal timeline must record regression or repair")
    previous_entries = git_head_timeline(root, path)
    if previous_entries is not None and entries:
        if entries[:len(previous_entries)] != previous_entries:
            errors.append(f"{rel}: Timeline must be append-only; earlier entries changed or reordered")

    task = meta.get("task", "null")
    if status in ("regressed", "repairing") and task == "null":
        errors.append(f"{rel}: status {status} requires a repair task")
    if task != "null" and task:
        task_name = task if task.endswith(".md") else task
        matches = list((root / "tasks").glob(f"{task_name}-*.md")) if task_name.isdigit() else [
            p for p in (root / "tasks").glob("*.md") if p.name == task_name
        ]
        if not matches and not (root / "tasks" / task_name).is_file():
            errors.append(f"{rel}: task reference does not exist: {task}")
    return errors, meta


def parse_index(path: Path) -> dict[str, dict[str, str]]:
    text = path.read_text(encoding="utf-8")
    rows: dict[str, dict[str, str]] = {}
    headers: list[str] | None = None
    for line in text.splitlines():
        if not line.startswith("|"):
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if headers is None:
            headers = cells
            continue
        if all(set(cell) <= {"-", ":"} for cell in cells):
            continue
        if len(cells) != len(headers):
            raise ValueError(f"INDEX row has {len(cells)} cells, expected {len(headers)}")
        row = dict(zip(headers, cells))
        row["Verify"] = row.get("Verify", "").strip("`")
        goal_id = row.get("ID", "")
        if goal_id in rows:
            raise ValueError(f"duplicate INDEX entry: {goal_id}")
        rows[goal_id] = row
    if headers is None:
        raise ValueError("INDEX.md must contain a markdown table")
    required_headers = {"ID", "Title", "Status", "Created", "Achieved", "Last verified", "Task", "Verify"}
    missing = required_headers - set(headers)
    if missing:
        raise ValueError(f"INDEX.md missing columns: {', '.join(sorted(missing))}")
    return rows


def audit_repository(root: Path) -> list[str]:
    errors: list[str] = []
    goals_dir = root / "goals"
    if not goals_dir.is_dir():
        return [f"{goals_dir}: goals directory missing"]
    for name in ("README.md", "INDEX.md"):
        path = goals_dir / name
        if not path.is_file():
            errors.append(f"{path}: required goal document missing")
    goal_paths = sorted(path for path in goals_dir.glob("G*.md") if path.is_file())
    metas: dict[str, dict[str, str]] = {}
    for path in goal_paths:
        goal_errors, meta = validate_goal(path, root)
        errors.extend(goal_errors)
        if meta and "id" in meta:
            if meta["id"] in metas:
                errors.append(f"{path.relative_to(root).as_posix()}: duplicate goal id {meta['id']}")
            else:
                metas[meta["id"]] = meta
    index_path = goals_dir / "INDEX.md"
    if index_path.is_file():
        try:
            rows = parse_index(index_path)
        except (OSError, ValueError) as exc:
            return errors + [f"goals/INDEX.md: {exc}"]
        for goal_id, meta in metas.items():
            row = rows.get(goal_id)
            if row is None:
                errors.append(f"goals/INDEX.md: missing entry for {goal_id}")
                continue
            expected = {
                "Title": meta.get("title", ""),
                "Status": meta.get("status", ""),
                "Created": meta.get("created_at", ""),
                "Achieved": meta.get("achieved_at", ""),
                "Last verified": meta.get("last_verified_at", ""),
                "Task": meta.get("task", ""),
                "Verify": meta.get("verify", ""),
            }
            for column, value in expected.items():
                if row.get(column, "") != value:
                    errors.append(
                        f"goals/INDEX.md: {goal_id} {column} mismatch: {row.get(column)!r} != {value!r}"
                    )
        for goal_id in rows:
            if goal_id not in metas:
                errors.append(f"goals/INDEX.md: entry {goal_id} has no goal file")
    for path in goals_dir.glob("*.md"):
        if path.name in ("README.md", "INDEX.md"):
            continue
        if not GOAL_FILE_RE.match(path.name) and path.name.startswith("G"):
            errors.append(f"{path.relative_to(root).as_posix()}: invalid goal filename")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit Nevaarize persistent goals")
    parser.add_argument("--root", default=str(ROOT))
    args = parser.parse_args()
    root = Path(args.root).resolve()
    errors = audit_repository(root)
    if errors:
        for error in errors:
            print(f"[FAIL] goals audit: {error}", file=sys.stderr)
        return 1
    goal_count = len(list((root / "goals").glob("G*.md")))
    print(f"[PASS] goals audit: {goal_count} goals validated, timeline and INDEX checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
