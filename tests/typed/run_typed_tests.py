#!/usr/bin/env python3
"""Comprehensive G005 optional static typed mode regression suite."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"
TYPED_EXAMPLES = ROOT / "examples" / "typed"


def run_cmd(args: list[str], input_text: str | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        args,
        cwd=str(ROOT),
        input=input_text,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        errors="replace",
        timeout=30,
    )


def test_legacy_equivalence() -> tuple[int, int]:
    proc = run_cmd([sys.executable, str(ROOT / "tests" / "typed" / "run_legacy_parse_equivalence.py"), "--verify"])
    if proc.returncode != 0:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        return 0, 1
    print(f"  {proc.stdout.strip()}")
    return 1, 1


def test_typed_examples_grammar_fmt_and_parity() -> tuple[int, int]:
    passed = 0
    total = 0
    for path in sorted(TYPED_EXAMPLES.glob("*.nva")):
        # 1. Grammar check
        total += 1
        g = run_cmd([str(BIN), "-grammar", str(path)])
        if g.returncode == 0:
            passed += 1
        else:
            print(f"[FAIL] grammar {path.name}: {g.stdout}\n{g.stderr}", file=sys.stderr)

        # 2. Formatter check (idempotent)
        total += 1
        f = run_cmd([str(BIN), "fmt", "--check", str(path)])
        if f.returncode == 0:
            passed += 1
        else:
            print(f"[FAIL] fmt --check {path.name}: {f.stdout}\n{f.stderr}", file=sys.stderr)

        # 3. Cross-engine parity: optimized JIT vs no-opt JIT vs reference evaluator
        total += 1
        v = run_cmd([str(BIN), "--verify-jit", str(path)])
        if v.returncode == 0:
            passed += 1
        else:
            print(f"[FAIL] --verify-jit {path.name}: {v.stdout}\n{v.stderr}", file=sys.stderr)
    return passed, total


POSITIVE_SNIPPETS: list[tuple[str, str]] = [
    ("scalar_bindings", 'a: int = 1\nb: float = 2.5\nc: bool = false\nd: string = "ok"\ne: any = 99\nprint(a, b, c, d, e)\n'),
    ("nested_generics", 'm: map<string, array<array<int>>> = {"k": [[1, 2], [3, 4]]}\nprint(m["k"][0][1])\n'),
    ("triple_nested_array", 'a: array<array<array<int>>> = [[[7]]]\nprint(a[0][0][0])\n'),
    ("empty_collections", 'a: array<int> = []\nm: map<string, int> = {}\nprint(len(a), len(m))\n'),
    ("inferred_return", 'function doubleIt(x: int) {\n    return x * 2\n}\nprint(doubleIt(6))\n'),
    ("typed_struct", 'struct Vec {\n    x: int,\n    y: int\n}\nv: Vec = Vec(2, 3)\nprint(v.x + v.y)\n'),
    ("async_typed", 'async function work(n: int): int {\n    return n + 5\n}\nt: task<int> = work(10)\nprint(await t)\n'),
    ("any_boundary", 'function legacy(x) {\n    return x + 1\n}\nfunction typed(n: int): int {\n    return n * 2\n}\nr: any = legacy(4)\nv: int = typed(r)\nprint(v)\n'),
    ("int_to_float_widen", 'f: float = 10\nprint(f)\n'),
]

NEGATIVE_SNIPPETS: list[tuple[str, str, str]] = [
    ("missing_param_type", 'function f(a: int, b): int {\n    return a\n}\n', "requires a type annotation"),
    ("missing_field_type", 'struct Bad {\n    x: int,\n    y\n}\n', "requires a type annotation"),
    ("unknown_type", 'x: NoSuchType = 1\n', "Unknown type 'NoSuchType'"),
    ("binding_mismatch", 'x: int = "hello"\n', "Type mismatch in binding 'x'"),
    ("reassignment_mismatch", 'x: int = 1\nx = "nope"\n', "Cannot assign value of type 'string' to variable 'x' of type 'int'"),
    ("local_reassignment_mismatch", 'function f(a: int): int {\n    loc = a\n    loc = "bad"\n    return a\n}\n', "Cannot assign value of type 'string' to variable 'loc' of type 'int'"),
    ("return_mismatch", 'function f(a: int): int {\n    return "wrong"\n}\n', "Return type mismatch: expected 'int', got 'string'"),
    ("inferred_return_conflict", 'function f(flag: bool) {\n    if (flag) {\n        return 1\n    }\n    return "two"\n}\n', "Inconsistent inferred return types"),
    ("arg_mismatch", 'function f(a: int): int {\n    return a\n}\nprint(f("bad"))\n', "Argument 1 to 'f' expects 'int', got 'string'"),
    ("arity_mismatch", 'function f(a: int, b: int): int {\n    return a + b\n}\nprint(f(1))\n', "Function 'f' expects 2 argument(s), got 1"),
    ("await_non_task", 'function f(x: int): int {\n    return await x\n}\n', "Cannot await non-task value of type 'int'"),
    ("extra_right_angle", 'a: array<int>> = []\n', "Unexpected extra '>'"),
    ("user_generic_rejected", 'struct Box {\n    v: int\n}\nb: Box<int> = Box(1)\n', "User-defined generic types are not supported"),
    ("array_elem_mismatch", 'a: array<int> = [1, "two"]\n', "Array element type mismatch: expected 'int', got 'string'"),
    ("map_key_mismatch", 'm: map<string, int> = {1: 2}\n', "Map key type mismatch: expected 'string', got 'int'"),
    ("map_value_mismatch", 'm: map<string, int> = {"a": "b"}\n', "Map value type mismatch: expected 'int', got 'string'"),
    ("array_index_non_int", 'a: array<int> = [1, 2]\nprint(a["zero"])\n', "Array index must be 'int', got 'string'"),
    ("unknown_struct_field", 'struct Pt {\n    x: int\n}\np: Pt = Pt(1)\nprint(p.z)\n', "Struct 'Pt' has no field 'z'"),
    ("empty_array_to_int", 'x: int = []\n', "Empty array literal cannot be assigned to 'int'"),
    ("empty_map_to_int", 'x: int = {}\n', "Empty map literal cannot be assigned to 'int'"),
]


def test_positive_snippets() -> tuple[int, int]:
    passed = 0
    total = 0
    with tempfile.TemporaryDirectory(prefix="nva_typed_pos_") as td:
        for name, code in POSITIVE_SNIPPETS:
            p = Path(td) / f"{name}.nva"
            p.write_text(code, encoding="utf-8")
            total += 1
            g = run_cmd([str(BIN), "-grammar", str(p)])
            r = run_cmd([str(BIN), "--verify-jit", str(p)])
            if g.returncode == 0 and r.returncode == 0:
                passed += 1
            else:
                print(f"[FAIL] positive {name}:\n  grammar rc={g.returncode} {g.stdout}{g.stderr}\n  verify rc={r.returncode} {r.stdout}{r.stderr}", file=sys.stderr)
        # Function type signature: validated statically, formatted, and executed on eval-oracle.
        fn_file = Path(td) / "function_type_param.nva"
        fn_file.write_text(
            'function inc(x: int): int {\n    return x + 1\n}\n'
            'function apply(fn: (int) -> int, v: int): int {\n    return fn(v)\n}\n'
            'print(apply(inc, 41))\n',
            encoding="utf-8",
        )
        total += 1
        g = run_cmd([str(BIN), "-grammar", str(fn_file)])
        f = run_cmd([str(BIN), "fmt", "--check", str(fn_file)])
        e = run_cmd([str(BIN), "--eval-oracle", str(fn_file)])
        if g.returncode == 0 and f.returncode == 0 and e.returncode == 0 and e.stdout.strip() == "42":
            passed += 1
        else:
            print(f"[FAIL] positive function_type_param:\n  g={g.returncode} {g.stdout}\n  f={f.returncode}\n  e={e.returncode} {e.stdout}{e.stderr}", file=sys.stderr)
    return passed, total


def test_negative_snippets() -> tuple[int, int]:
    passed = 0
    total = 0
    with tempfile.TemporaryDirectory(prefix="nva_typed_neg_") as td:
        for name, code, expected in NEGATIVE_SNIPPETS:
            p = Path(td) / f"{name}.nva"
            p.write_text(code, encoding="utf-8")
            total += 1
            g = run_cmd([str(BIN), "-grammar", str(p)])
            combined = g.stdout + g.stderr
            if g.returncode != 0 and expected in combined:
                passed += 1
            else:
                print(f"[FAIL] negative {name}: rc={g.returncode}, expected '{expected}', got:\n{combined}", file=sys.stderr)
    return passed, total


def test_lsp_typed_diagnostics() -> tuple[int, int]:
    def frame(obj: dict) -> bytes:
        body = json.dumps(obj).encode("utf-8")
        return f"Content-Length: {len(body)}\r\n\r\n".encode("ascii") + body

    messages = b"".join([
        frame({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}}),
        frame({"jsonrpc": "2.0", "method": "initialized", "params": {}}),
        frame({
            "jsonrpc": "2.0",
            "method": "textDocument/didOpen",
            "params": {
                "textDocument": {
                    "uri": "file:///tmp/typedDiag.nva",
                    "languageId": "nevaarize",
                    "version": 1,
                    "text": 'count: int = "wrong"\n',
                }
            },
        }),
        frame({"jsonrpc": "2.0", "id": 2, "method": "shutdown", "params": None}),
        frame({"jsonrpc": "2.0", "method": "exit", "params": None}),
    ])
    proc = subprocess.run(
        [str(BIN), "lsp"],
        cwd=str(ROOT),
        input=messages,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=15,
    )
    text = proc.stdout.decode("utf-8", errors="replace")
    ok = proc.returncode == 0 and "type.assignmentMismatch" in text
    if not ok:
        print(f"[FAIL] lsp typed diagnostics rc={proc.returncode}:\n{text}", file=sys.stderr)
        return 0, 1
    return 1, 1


def test_runtime_boundaries() -> tuple[int, int]:
    passed = 0
    total = 0
    with tempfile.TemporaryDirectory(prefix="nva_typed_bnd_") as td:
        # Valid any -> int unbox across engines
        ok_file = Path(td) / "boundary_ok.nva"
        ok_file.write_text(
            'function rawInt(): any {\n    return 123\n}\n'
            'x: int = rawInt()\n'
            'print(x + 1)\n',
            encoding="utf-8",
        )
        total += 1
        v = run_cmd([str(BIN), "--verify-jit", str(ok_file)])
        if v.returncode == 0:
            passed += 1
        else:
            print(f"[FAIL] boundary_ok: {v.stdout}\n{v.stderr}", file=sys.stderr)

        # Failing any -> int unbox must fail closed with runtime boundary violation on all engines
        bad_file = Path(td) / "boundary_fail.nva"
        bad_file.write_text(
            'function rawStr(): any {\n    return "oops"\n}\n'
            'x: int = rawStr()\n'
            'print(x)\n',
            encoding="utf-8",
        )
        total += 1
        r_jit = run_cmd([str(BIN), str(bad_file)])
        r_noopt = run_cmd([str(BIN), "--jit-no-opt", str(bad_file)])
        r_eval = run_cmd([str(BIN), "--eval-oracle", str(bad_file)])
        if (
            r_jit.returncode != 0
            and r_noopt.returncode != 0
            and r_eval.returncode != 0
            and "Runtime type boundary violation" in (r_jit.stdout + r_jit.stderr)
            and "Runtime type boundary violation" in (r_noopt.stdout + r_noopt.stderr)
            and "Runtime type boundary violation" in (r_eval.stdout + r_eval.stderr)
        ):
            passed += 1
        else:
            print(
                f"[FAIL] boundary_fail:\n  jit=({r_jit.returncode}) {r_jit.stdout}{r_jit.stderr}\n"
                f"  noopt=({r_noopt.returncode}) {r_noopt.stdout}{r_noopt.stderr}\n"
                f"  eval=({r_eval.returncode}) {r_eval.stdout}{r_eval.stderr}",
                file=sys.stderr,
            )
    return passed, total


def main() -> int:
    if not BIN.exists():
        print(f"[FAIL] binary missing: {BIN}", file=sys.stderr)
        return 1

    print("[*] Running G005 optional static typed mode suite...")
    checks = [
        ("legacy equivalence", test_legacy_equivalence),
        ("typed examples", test_typed_examples_grammar_fmt_and_parity),
        ("positive snippets", test_positive_snippets),
        ("negative snippets", test_negative_snippets),
        ("runtime boundaries", test_runtime_boundaries),
        ("lsp diagnostics", test_lsp_typed_diagnostics),
    ]
    total_passed = 0
    total_count = 0
    for label, fn in checks:
        p, t = fn()
        total_passed += p
        total_count += t
        status = "PASS" if p == t else "FAIL"
        print(f"[{status}] {label}: {p}/{t}")

    print(f"\n[SUMMARY] typed suite: {total_passed}/{total_count}")
    return 0 if total_passed == total_count else 1


if __name__ == "__main__":
    raise SystemExit(main())
