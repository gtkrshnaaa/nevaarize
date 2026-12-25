#!/usr/bin/env python3
"""Enforce bounded source-unit size for the formerly monolithic core units."""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LIMITED = (
    "core/src/jit/jit_expr.cpp",
    "core/src/jit/jit_stmt.cpp",
    "core/src/jit/jit_stdlib_bridge.cpp",
    "core/src/jit/jit_compiler.cpp",
    "core/src/jit/jit_runtime.cpp",
    "core/stdlib/src/http.cpp",
    "core/src/evaluator.cpp",
)
MAX_LINES = 1000


def main() -> int:
    problems: list[str] = []
    for relative in LIMITED:
        path = ROOT / relative
        if not path.is_file():
            problems.append(f"missing source wrapper: {relative}")
            continue
        lines = path.read_text(encoding="utf-8").splitlines()
        if len(lines) > MAX_LINES:
            problems.append(f"{relative}: {len(lines)} lines exceeds {MAX_LINES}")
        text = path.read_text(encoding="utf-8")
        for include in re.findall(r'#include\s+"([^"]+)"', text):
            part = path.parent / include
            if not part.is_file():
                problems.append(f"{relative}: missing decomposition part {include}")
                continue
            part_lines = part.read_text(encoding="utf-8").splitlines()
            if len(part_lines) > MAX_LINES:
                problems.append(f"{part.relative_to(ROOT)}: {len(part_lines)} lines exceeds {MAX_LINES}")
    if problems:
        for problem in problems:
            print(f"[FAIL] source size audit: {problem}", file=sys.stderr)
        return 1
    print(f"[PASS] source size audit: {len(LIMITED)} core units and all decomposition parts are <= {MAX_LINES} lines")
    return 0


if __name__ == "__main__":
    sys.exit(main())
