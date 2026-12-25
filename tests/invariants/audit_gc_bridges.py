#!/usr/bin/env python3
"""Mechanical audit of GC bridge guards and banned legacy/conservative APIs."""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CORE = ROOT / "core"
BRIDGE_FILES = [
    CORE / "src/jit/jit_runtime.cpp",
    CORE / "src/jit/jit_stdlib_bridge.cpp",
    CORE / "src/jit/jit_system_bridge.cpp",
    CORE / "src/jit/jit_crypto_bridge.cpp",
    CORE / "src/jit/jit_orchestrator_bridge.cpp",
]
BANNED_TOKENS = [
    "scanStackRoots",
    "nvaGcSpilledRegs",
    "setStackTop",
    "getaddrinfo",
    "gethostbyname",
    "getnameinfo",
    "netdb.h",
]
ALLOW_UNGUARDED = {
    "nevaarize_hardware_trap_handler",
    "jit_raise_runtime_error",
    "jit_throw_from_runtime",
    "jit_push_exception_frame",
    "jit_pop_exception_frame",
    "jit_get_current_exception",
    "jit_pop_frames_for_rbp",
    "jit_gc_frame_push",
    "jit_gc_frame_pop_rbp",
    "jit_gc_safepoint_impl",
    "jit_alloc_string",
}
ALLOCATION_TOKENS = (
    "jit_gc_alloc",
    "jit_alloc_array",
    "jit_alloc_typed_array",
    "jit_alloc_map",
    "jit_alloc_struct",
    "jit_alloc_string_len",
    "jit_alloc_string_n",
    "jit_alloc_string(",
    "jit_array_push_typed",
    "jit_array_set_typed",
    "jit_array_rebuild",
    "jit_map_set_typed",
    "jit_map_resize",
    "jit_value_to_result",
    "cryptoBridgeAlloc",
)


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


def iter_functions(path: Path):
    text = read_expanded(path)
    pattern = re.compile(r'extern\s+"C"[^;\n]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{}]*\)\s*\{', re.S)
    for match in pattern.finditer(text):
        start = match.end() - 1
        depth = 0
        pos = start
        while pos < len(text):
            ch = text[pos]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    break
            pos += 1
        body = text[start:pos + 1]
        yield match.group(1), body, text.count("\n", 0, match.start()) + 1


def main() -> int:
    errors: list[str] = []
    if not CORE.is_dir():
        print(f"[FAIL] core directory missing: {CORE}", file=sys.stderr)
        return 1
    for path in sorted(CORE.rglob("*")):
        if not path.is_file() or path.suffix not in {".cpp", ".hpp", ".h", ".inc"}:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for token in BANNED_TOKENS:
            if token in text:
                errors.append(f"{path.relative_to(ROOT)} contains banned legacy token: {token}")

    guarded_allocators = 0
    for path in BRIDGE_FILES:
        for name, body, line in iter_functions(path):
            allocates = any(token in body for token in ALLOCATION_TOKENS)
            if not allocates:
                continue
            if name in ALLOW_UNGUARDED:
                continue
            if "JITExecutionGuard" not in body:
                errors.append(f"{path.relative_to(ROOT)}:{line}: allocating bridge {name} lacks JITExecutionGuard")
            else:
                guarded_allocators += 1

    gc_header = (CORE / "include/gc.hpp").read_text(encoding="utf-8")
    if "nvaGcRuntimeGuardDepth" not in gc_header or "collectionsDeferred" not in gc_header:
        errors.append("gc.hpp does not defer collections through nvaGcRuntimeGuardDepth")
    if "markPreciseFrames" not in gc_header or "preciseFrames" not in gc_header:
        errors.append("gc.hpp missing precise frame root tracking")
    jit_header = (CORE / "include/jit.hpp").read_text(encoding="utf-8")
    if "nvaGcRuntimeGuardDepth++" not in jit_header:
        errors.append("JITExecutionGuard does not enter deferred collection depth")

    if errors:
        for error in errors:
            print(f"[FAIL] gc bridge audit: {error}", file=sys.stderr)
        return 1
    print(f"[PASS] gc bridge audit: {guarded_allocators} allocating bridge entrypoints guarded; "
          f"no legacy conservative/network resolver tokens remain")
    return 0


if __name__ == "__main__":
    sys.exit(main())
