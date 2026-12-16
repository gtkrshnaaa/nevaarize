"""Audit runtime dynamic linkage against the strict system-runtime allowlist."""

from pathlib import Path
import os
import re
import subprocess

from .rules import ALLOWED_LINKED_LIBRARY_PATTERN

ALLOWED_LIBRARY_RE = re.compile(ALLOWED_LINKED_LIBRARY_PATTERN)


def is_allowed_library(name: str) -> bool:
    return ALLOWED_LIBRARY_RE.match(os.path.basename(name)) is not None


def audit_ldd_output(output: str) -> list[str]:
    errors: list[str] = []
    for raw_line in output.splitlines():
        line = raw_line.strip()
        if not line or "statically linked" in line or "not a dynamic executable" in line:
            continue
        if "=>" in line:
            name, rest = [part.strip() for part in line.split("=>", 1)]
            if "not found" in rest:
                errors.append(f"missing dynamic library dependency: {name}")
                continue
        elif line.startswith("/"):
            name = line.split()[0]
        else:
            name = line.split()[0]
        if name and not is_allowed_library(name):
            errors.append(f"forbidden dynamic library dependency: {name}")
    return errors


def audit_binary(binary: Path) -> list[str]:
    path = Path(binary)
    if not path.is_file():
        return [f"binary not found: {path}"]
    env = {
        "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
        "LC_ALL": "C",
    }
    try:
        result = subprocess.run(
            ["ldd", str(path)],
            capture_output=True,
            text=True,
            timeout=30,
            env=env,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        return [f"unable to inspect dynamic linkage of {path}: {exc}"]
    combined = result.stdout + "\n" + result.stderr
    errors = audit_ldd_output(combined)
    static_markers = ("not a dynamic executable", "statically linked")
    if result.returncode != 0 and not errors and not any(marker in combined for marker in static_markers):
        errors.append(f"ldd failed for {path} with exit code {result.returncode}")
    return errors
