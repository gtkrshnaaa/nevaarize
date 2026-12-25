#!/usr/bin/env python3
"""Mechanical audit for longjmp-safe JIT bridge error paths.

Language exceptions jump out of native bridge frames without running C++
destructors. Direct error raises must therefore not execute while heap-owning
locals, mutex lock guards, or active catch exception objects are in scope.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BRIDGE_FILES = [
    ROOT / "core/src/jit/jit_runtime.cpp",
    ROOT / "core/src/jit/jit_stdlib_bridge.cpp",
    ROOT / "core/src/jit/jit_json_parser.cpp",
    ROOT / "core/src/jit/jit_system_bridge.cpp",
    ROOT / "core/src/jit/jit_crypto_bridge.cpp",
    ROOT / "core/src/jit/jit_orchestrator_bridge.cpp",
]

RAISE_RE = re.compile(
    r"\b(jit_raise_runtime_error|jit_fail_runtime|jit_throw_from_runtime|"
    r"jitRequireString|jitRequireArray|jitRequireMap)\s*\("
)
DYNAMIC_CATCH_RAISE_RE = re.compile(
    r"\bjit_(?:raise_runtime_error|fail_runtime)\s*\(\s*e\.what\s*\(\s*\)\s*\)"
)
HEAP_LOCAL_RE = re.compile(
    r"\bstd::(?:string|vector|unordered_map|unordered_set|unique_ptr|ifstream|ofstream|"
    r"ostringstream|istringstream|stringstream)\b"
)
LOCK_GUARD_RE = re.compile(r"\bstd::(?:lock_guard|unique_lock)\b")
CATCH_RE = re.compile(r"\bcatch\s*\(")


def read_expanded(path: Path) -> str:
    def expand(current: Path, seen: set[Path]) -> str:
        text = current.read_text(encoding="utf-8")
        output: list[str] = []
        for line in text.splitlines(keepends=True):
            match = re.match(r'\s*#include\s+"([^"]+)"', line)
            if match:
                child = (current.parent / match.group(1)).resolve()
                if child.is_file() and child.suffix == ".inc" and child not in seen:
                    seen.add(child)
                    output.append(expand(child, seen))
                    continue
            output.append(line)
        return "".join(output)
    return expand(path, {path.resolve()})


def strip_comments_and_strings(text: str) -> str:
    out: list[str] = []
    i = 0
    n = len(text)
    state = "normal"
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "normal":
            if ch == "/" and nxt == "/":
                state = "line_comment"
                out.append("  ")
                i += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block_comment"
                out.append("  ")
                i += 2
                continue
            if ch == '"':
                state = "string"
                out.append(" ")
                i += 1
                continue
            if ch == "'":
                state = "char"
                out.append(" ")
                i += 1
                continue
            out.append(ch)
            i += 1
            continue
        if state == "line_comment":
            if ch == "\n":
                out.append("\n")
                state = "normal"
            else:
                out.append(" ")
            i += 1
            continue
        if state == "block_comment":
            if ch == "*" and nxt == "/":
                out.append("  ")
                state = "normal"
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
            continue
        if state == "string":
            if ch == "\\":
                out.append(" ")
                if i + 1 < n:
                    out.append("\n" if nxt == "\n" else " ")
                i += 2
                continue
            if ch == '"':
                state = "normal"
            out.append(" ")
            i += 1
            continue
        if state == "char":
            if ch == "\\":
                out.append(" ")
                if i + 1 < n:
                    out.append("\n" if nxt == "\n" else " ")
                i += 2
                continue
            if ch == "'":
                state = "normal"
            out.append(" ")
            i += 1
            continue
    return "".join(out)


def main() -> int:
    errors: list[str] = []
    raise_sites = 0
    for path in BRIDGE_FILES:
        original = read_expanded(path)
        cleaned = strip_comments_and_strings(original)
        for match in DYNAMIC_CATCH_RAISE_RE.finditer(cleaned):
            line = cleaned.count("\n", 0, match.start()) + 1
            errors.append(
                f"{path.relative_to(ROOT)}:{line}: raise uses e.what() while exception object is active"
            )

        # Scope stack: each entry tracks heap-owning locals, lock guards, and catch context.
        scopes: list[dict[str, list[str] | int | bool]] = []

        def scope_has(key: str) -> bool:
            return any(scope.get(key) for scope in scopes)

        for line_no, raw_line in enumerate(cleaned.splitlines(), 1):
            line = raw_line
            stripped = line.strip()
            if not stripped:
                continue

            # Raise checks use state active before this line's closing braces.
            for match in RAISE_RE.finditer(line):
                raise_sites += 1
                active_heaps = []
                active_locks = []
                active_catches = 0
                for scope in scopes:
                    active_heaps.extend(scope["heap"])
                    active_locks.extend(scope["lock"])
                    active_catches += int(scope["catch"])
                if active_heaps:
                    errors.append(
                        f"{path.relative_to(ROOT)}:{line_no}: direct raise with heap locals in scope: "
                        f"{', '.join(sorted(set(active_heaps)))}"
                    )
                if active_locks:
                    errors.append(
                        f"{path.relative_to(ROOT)}:{line_no}: direct raise with lock guard in scope"
                    )
                if active_catches:
                    errors.append(
                        f"{path.relative_to(ROOT)}:{line_no}: direct raise inside catch block"
                    )

            # Process braces in order so scope-local declarations close correctly.
            last_open = -1
            for idx, ch in enumerate(line):
                if ch == "{":
                    prefix = line[:idx]
                    active_catch = 1 if any(scope["catch"] for scope in scopes) else 0
                    is_type_scope = re.search(
                        r"\b(?:namespace|class|struct|union|enum|extern)\b", prefix
                    ) is not None
                    scope = {
                        "heap": [],
                        "lock": [],
                        "catch": active_catch,
                        "local": not is_type_scope,
                    }
                    if re.search(r"\bcatch\b", prefix):
                        scope["catch"] = 1
                    scopes.append(scope)
                    last_open = idx
                elif ch == "}":
                    if scopes:
                        scopes.pop()

            # Declarations belong to the currently open local scope (after braces on this line).
            if scopes and scopes[-1]["local"]:
                decl_text = line[last_open + 1:] if last_open >= 0 else line
                for match in HEAP_LOCAL_RE.finditer(decl_text):
                    token = match.group(0)
                    if token not in scopes[-1]["heap"]:
                        scopes[-1]["heap"].append(token)
                if LOCK_GUARD_RE.search(decl_text):
                    scopes[-1]["lock"].append("lock_guard")

    # Require the stack conversion helpers used by fixed error paths.
    runtime_text = read_expanded(ROOT / "core/src/jit/jit_runtime.cpp")
    if "jit_try_alloc_string_copy" not in runtime_text:
        errors.append("jit_runtime.cpp missing jit_try_alloc_string_copy longjmp-safe allocation helper")

    if errors:
        for error in errors:
            print(f"[FAIL] longjmp error-path audit: {error}", file=sys.stderr)
        return 1
    print(
        f"[PASS] longjmp error-path audit: {raise_sites} direct raise/fail/throw sites checked; "
        "no heap-owning locals, lock guards, or active catch frames at direct raise points"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
