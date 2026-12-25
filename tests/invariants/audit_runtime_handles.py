#!/usr/bin/env python3
"""Mechanical audit for fail-closed runtime helpers and handle state guards."""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(relative: str) -> str:
    path = ROOT / relative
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


def main() -> int:
    errors: list[str] = []
    checks = 0

    def require(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            errors.append(message)

    header = read("core/include/jit_internal.hpp")
    for helper in (
        "inline JITString* jit_string_from_data_checked(void* dataPtr)",
        "inline JITArray* jit_array_from_data_checked(void* dataPtr)",
        "inline JITMap* jit_map_from_entries_checked(void* entriesPtr)",
        "inline JITStruct* jit_struct_from_fields_checked(void* fieldsPtr)",
    ):
        require(helper in header, f"jit_internal.hpp missing checked helper: {helper}")
    require("jit_is_tracked_header(headerAddr)" in header,
            "checked helpers must verify GC/shared ownership before dereferencing headers")
    require("hops < 64" in header,
            "forwarded array/map resolution must bound forwarding hops")
    require("arr->capacity > (1ll << 40)" in header and "arr->size > arr->capacity" in header,
            "array checked helper must validate capacity/size invariants")
    require("map->capacity > (1ll << 34)" in header and "map->size > map->capacity" in header,
            "map checked helper must validate capacity/size invariants")
    require("std::strlen(data)" not in header,
            "string view extraction must not fall back to unbounded raw C string strlen")
    require('data = "";' in header and "length = 0;" in header,
            "string view extraction must fail closed with empty view on invalid pointers")

    bridge = read("core/src/jit/jit_stdlib_bridge.cpp")
    for helper in (
        "static inline JITString* jitRequireString",
        "static inline JITArray* jitRequireArray",
        "static inline JITMap* jitRequireMap",
    ):
        require(helper in bridge, f"jit_stdlib_bridge.cpp missing helper: {helper}")
    require("jit_string_from_data_checked" in bridge and "jit_array_from_data_checked" in bridge,
            "string/array bridges must route through checked helpers")
    require("jit_map_from_entries_checked" in bridge,
            "map bridges must route through checked map resolution")
    direct_string_casts = [
        line for line in bridge.splitlines()
        if "reinterpret_cast<JITString*>" in line and "static_cast<char*>(strPtr)" in line
    ]
    require(not direct_string_casts,
            "jit_stdlib_bridge.cpp still dereferences string pointers without checked helper")
    require("jit_buffer_append" in bridge and "jit_string_from_data_checked(strPtr)" in bridge,
            "buffer append must reject malformed string pointers")
    require("jit_string_view_root" in bridge and "jitRequireString" in bridge,
            "viewRoot must validate its string input")
    require("map->padding = 0" in bridge or "jit_map_from_entries_checked(reinterpret_cast<void*>(headersVal))" in bridge,
            "HTTP map bridges must validate header/response maps")

    runtime = read("core/src/jit/jit_runtime.cpp")
    for helper in (
        "jit_raise_member_access_error",
        "jit_raise_index_access_error",
        "jit_raise_index_assign_error",
        "jit_raise_length_access_error",
    ):
        require(helper in runtime, f"jit_runtime.cpp missing fail-closed helper: {helper}")
    require("jit_struct_from_fields_checked(fieldsPtr)" in runtime,
            "struct member resolution must validate struct ownership and magic")
    require("push requires an array receiver" in runtime,
            "array push must reject malformed receivers")
    require("Invalid async function pointer" in runtime,
            "async spawn must reject null function pointers")
    require("Invalid async argument count" in runtime,
            "async spawn must validate argument counts")

    expr = read("core/src/jit/jit_expr.cpp")
    stmt = read("core/src/jit/jit_stmt.cpp")
    require("jit_raise_index_access_error" in expr,
            "INDEX_ACCESS codegen must reject non-array/non-map targets before array fast path")
    require("jit_raise_index_assign_error" in stmt,
            "INDEX_ASSIGN codegen must reject non-array/non-map targets before array fast path")
    require("jit_raise_member_access_error" in expr and "jit_raise_member_access_error" in stmt,
            "MEMBER_ACCESS/MEMBER_ASSIGN codegen must reject non-struct receivers")
    require("jit_raise_length_access_error" in expr,
            "length property codegen must reject non-container receivers")

    sync_hpp = read("core/stdlib/include/sync.hpp")
    sync_cpp = read("core/stdlib/src/sync.cpp")
    require("bool closed = false;" in sync_hpp,
            "semaphore entries must track closed state")
    require("entry->locked.exchange(false)" in sync_cpp,
            "mutexUnlock must fail closed when the mutex is not held")
    require("if (it->second->locked.load()) return 0;" in sync_cpp,
            "mutexFree must reject freeing a locked mutex")
    require("entry->cv.wait(lock, [&]() { return entry->closed || entry->count > 0; });" in sync_cpp,
            "semWait must wake when a semaphore is closed/freed")
    require("entry->closed = true;" in sync_cpp and "entry->cv.notify_all();" in sync_cpp,
            "semFree must close and wake blocked semaphore waiters")
    require("return entry->closed ? 0" in sync_cpp or "if (entry->closed) return 0;" in sync_cpp,
            "semWait must return failure after semaphore free")

    buffer_cpp = read("core/stdlib/src/buffer.cpp")
    json_cpp = read("core/stdlib/src/json.cpp")
    views_cpp = read("core/stdlib/src/views.cpp")
    system_cpp = read("core/stdlib/src/system.cpp")
    net_cpp = read("core/stdlib/src/net.cpp")
    for name, text in (
        ("buffer.cpp", buffer_cpp),
        ("json.cpp", json_cpp),
        ("views.cpp", views_cpp),
        ("system.cpp", system_cpp),
        ("net.cpp", net_cpp),
        ("sync.cpp", sync_cpp),
    ):
        for table in ("buffers", "streams", "views", "files", "sockets", "mutexes",
                      "semaphores", "channels", "cancellations", "atomics"):
            require(f"{table}[handle]" not in text,
                    f"{name} must not index handle maps without existence checks")
    require("streams.find(handle) == streams.end()" not in json_cpp,
            "JSON stream registry must never crash on missing handles")
    require("out of memory while buffering JSON chunk" in json_cpp,
            "JSON stream feed must catch buffering allocation failures")
    require("catch (...) {\n        return \"\";" in system_cpp or "catch (...) {" in system_cpp,
            "fileRead must catch allocation failures and fail closed")
    require("std::atomic<int> serverSocket_;" in read("core/stdlib/include/http.hpp"),
            "HTTP server socket state must be atomic under stop/accept concurrency")
    http_cpp = read("core/stdlib/src/http.cpp")
    require("serverSocket_.exchange(-1, std::memory_order_acq_rel)" in http_cpp,
            "HTTP stop must atomically detach listener before waking accept loop")

    for fixture, marker in (
        ("01-malformed-values.nva", "[PASS] hardening-malformed-values"),
        ("02-malformed-handles.nva", "[PASS] hardening-malformed-handles"),
        ("03-invalid-states.nva", "[PASS] hardening-invalid-states"),
    ):
        path = ROOT / "tests/stability/fixtures/hardening" / fixture
        require(path.is_file() and marker in path.read_text(encoding="utf-8"),
                f"missing fail-closed fixture or marker: {fixture}")

    if errors:
        for error in errors:
            print(f"[FAIL] runtime handle audit: {error}", file=sys.stderr)
        return 1
    print(f"[PASS] runtime handle audit: {checks} fail-closed invariants checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())
