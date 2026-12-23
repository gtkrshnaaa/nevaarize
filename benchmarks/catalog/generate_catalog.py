#!/usr/bin/env python3
"""Generate the deterministic G001 benchmark catalog."""

from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = Path(__file__).resolve().parent / "categories.json"
TARGETS = ["nevaarize", "c", "cpp", "rust", "zig", "go", "luajit", "php", "node"]
DOMAINS = [
    "numeric", "arrays", "strings", "collections", "memory", "functions",
    "compiler_runtime", "concurrency", "io_storage", "network",
    "systems_security", "backend", "graphics", "ml", "algorithms", "reliability",
]
MODULUS = 1000003

THREAD_TARGETS = ["nevaarize", "c", "cpp", "rust", "zig", "go"]
THREAD_EXCLUDED = {
    "luajit": "LuaJIT standard runtime lacks in-process joinable thread spawning without platform FFI.",
    "php": "PHP 8 JIT command line runtime lacks in-process joinable thread spawning without extensions.",
    "node": "Node.js uses event-loop worker_threads rather than synchronous joinable threads.",
}
JSON_TARGETS = ["nevaarize", "go", "node", "php"]
JSON_EXCLUDED = {
    "c": "C standard library does not provide a JSON parser or serializer.",
    "cpp": "C++ standard library does not provide a JSON parser or serializer.",
    "rust": "Rust standard library does not provide a JSON parser or serializer.",
    "zig": "Zig standard library does not provide a JSON parser or serializer.",
    "luajit": "LuaJIT standard runtime does not provide a JSON parser or serializer.",
}

SPECS = {
    "int_mix": {
        "description": "Integer multiply-add-xor chain modulo 1000003.",
        "domain": "numeric",
        "n": [2000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000, 160000],
        "ops": lambda n: n,
    },
    "int_divmod": {
        "description": "Integer division and modulo with nonzero divisors.",
        "domain": "reliability",
        "n": [1000, 2000, 3000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 40000, 50000, 60000, 80000],
        "ops": lambda n: n,
    },
    "float_ops": {
        "description": "Exact binary floating point accumulation loop.",
        "domain": "numeric",
        "n": [2000, 4000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000, 140000, 160000],
        "ops": lambda n: n,
    },
    "array_sum": {
        "description": "Array fill and reduction modulo 1000003.",
        "domain": "arrays",
        "n": [100, 200, 400, 800, 1200, 1600, 2400, 3200, 4800, 6400, 8000, 12000, 16000, 24000],
        "ops": lambda n: n,
    },
    "array_map": {
        "description": "Array transform and reduction modulo 1000003.",
        "domain": "arrays",
        "n": [100, 200, 400, 800, 1200, 1600, 2400, 3200, 4800, 6400, 8000, 12000, 16000, 24000],
        "ops": lambda n: n,
    },
    "array_sort": {
        "description": "Insertion sort over deterministic integers with weighted checksum.",
        "domain": "algorithms",
        "n": [30, 40, 50, 60, 80, 100, 120, 150, 180, 220, 260, 300, 360, 420],
        "ops": lambda n: n * n,
    },
    "array_matmul": {
        "description": "Square integer matrix multiply modulo 1000003.",
        "domain": "ml",
        "n": [8, 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 44, 48],
        "ops": lambda n: n * n * n,
    },
    "array_stencil": {
        "description": "Four-pass 1D three-point stencil update.",
        "domain": "graphics",
        "n": [100, 200, 400, 600, 800, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000],
        "ops": lambda n: n * 4,
    },
    "string_append": {
        "description": "Repeated ASCII string append with length checksum.",
        "domain": "strings",
        "n": [200, 500, 1000, 2000, 3000, 4000, 5000, 6000, 8000, 10000, 12000, 16000, 20000, 24000],
        "ops": lambda n: n * 2,
    },
    "string_hash": {
        "description": "Rolling hash over deterministic ASCII bytes.",
        "domain": "network",
        "n": [2000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000, 160000],
        "ops": lambda n: n,
    },
    "string_split_join": {
        "description": "Build comma text, split it, and join with pipes.",
        "domain": "strings",
        "n": [20, 30, 40, 50, 60, 80, 100, 120, 150, 180, 220, 260, 320, 400],
        "ops": lambda n: n * 3,
    },
    "map_int": {
        "description": "Integer key map insert and lookup sum.",
        "domain": "collections",
        "n": [200, 400, 600, 800, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000, 12000],
        "ops": lambda n: n * 2,
    },
    "map_string": {
        "description": "String key map insert and lookup sum.",
        "domain": "backend",
        "n": [200, 300, 400, 500, 600, 800, 1000, 1200, 1500, 1800, 2200, 2600, 3000, 3600],
        "ops": lambda n: n * 2,
    },
    "queue_ops": {
        "description": "Queue enqueue, dequeue, and checksum sum.",
        "domain": "collections",
        "n": [1000, 2000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000],
        "ops": lambda n: n * 2,
    },
    "control_fib": {
        "description": "Recursive Fibonacci call tree.",
        "domain": "functions",
        "n": [14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27],
        "ops": lambda n: n,
    },
    "control_call": {
        "description": "Repeated direct function call chain.",
        "domain": "functions",
        "n": [1000, 2000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000],
        "ops": lambda n: n,
    },
    "alloc_churn": {
        "description": "Small dynamic array allocation churn with checksum.",
        "domain": "memory",
        "n": [200, 400, 600, 800, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000, 12000],
        "ops": lambda n: n,
    },
    "algo_sieve": {
        "description": "Sieve of Eratosthenes prime count and sum checksum.",
        "domain": "algorithms",
        "n": [1000, 2000, 4000, 6000, 8000, 10000, 15000, 20000, 30000, 40000, 50000, 60000, 80000, 100000],
        "ops": lambda n: n,
    },
    "algo_knapsack": {
        "description": "0/1 knapsack dynamic programming with derived items.",
        "domain": "algorithms",
        "n": [20, 25, 30, 35, 40, 50, 60, 70, 80, 90, 100, 120, 140, 160],
        "ops": lambda n: n * n,
    },
    "algo_lcs": {
        "description": "Longest common subsequence dynamic programming.",
        "domain": "algorithms",
        "n": [20, 25, 30, 35, 40, 45, 50, 60, 70, 80, 90, 100, 110, 120],
        "ops": lambda n: n * n,
    },
    "crypto_lcg": {
        "description": "Deterministic linear congruential checksum chain.",
        "domain": "systems_security",
        "n": [2000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000, 120000, 160000],
        "ops": lambda n: n,
    },
    "io_file": {
        "description": "Write deterministic bytes to a temporary file and read them back.",
        "domain": "io_storage",
        "n": [500, 1000, 2000, 3000, 5000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 80000, 100000],
        "ops": lambda n: n,
    },
    "thread_parallel": {
        "description": "Four parallel thread or task reductions joined deterministically.",
        "domain": "concurrency",
        "n": [1000, 2000, 4000, 8000, 16000],
        "ops": lambda n: n * 4,
        "targets": THREAD_TARGETS,
        "excluded": THREAD_EXCLUDED,
    },
    "json_ops": {
        "description": "Build JSON, parse it with the standard library, and checksum values.",
        "domain": "backend",
        "n": [10, 20, 40, 80, 160],
        "ops": lambda n: n,
        "targets": JSON_TARGETS,
        "excluded": JSON_EXCLUDED,
    },
}

RUNTIME = [
    ("runtime.startup.p01", "Runtime startup probe 1", 1),
    ("runtime.startup.p02", "Runtime startup probe 2", 2),
    ("runtime.startup.p03", "Runtime startup probe 3", 3),
]


def build_document() -> dict:
    operations = {
        "noop": {
            "description": "No-op checksum probe used for external runtime timing.",
            "targets": TARGETS,
        }
    }
    categories: list[dict] = []
    for op, spec in SPECS.items():
        targets = spec.get("targets", TARGETS)
        excluded = spec.get("excluded", {})
        operations[op] = {
            "description": spec["description"],
            "domain": spec["domain"],
            "targets": targets,
        }
        for index, n in enumerate(spec["n"], 1):
            categories.append({
                "id": f"{spec['domain']}.{op}.p{index:02d}",
                "domain": spec["domain"],
                "title": f"{spec['description']} profile {index:02d}",
                "kind": "runtime",
                "external": False,
                "op": op,
                "n": n,
                "seed": index,
                "ops": spec["ops"](n),
                "unit": "ops/sec",
                "targets": targets,
                "excluded": excluded,
                "checksum": "cross-language parity modulo 1000003",
            })
    for cid, title, seed in RUNTIME:
        categories.append({
            "id": cid,
            "domain": "compiler_runtime",
            "title": title,
            "kind": "runtime",
            "external": True,
            "op": "noop",
            "n": 0,
            "seed": seed,
            "ops": 1,
            "unit": "ms",
            "targets": TARGETS,
            "excluded": {},
            "checksum": "noop checksum 0",
        })
    return {
        "schema_version": 1,
        "modulus": MODULUS,
        "targets": TARGETS,
        "domains": DOMAINS,
        "operations": operations,
        "categories": categories,
    }


def main() -> int:
    document = build_document()
    OUTPUT.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    print(
        f"wrote {len(document['categories'])} categories across "
        f"{len(document['domains'])} domains to {OUTPUT}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
