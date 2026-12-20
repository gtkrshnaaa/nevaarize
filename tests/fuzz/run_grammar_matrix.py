#!/usr/bin/env python3
"""Deterministic full-grammar feature matrix across Nevaarize execution modes.

This complements byte-mutation fuzzing and the structured JIT fuzzer with a
readable feature matrix covering every parser statement/expression family,
operator family, declaration form, and standard-library module surface. Each
case must produce the same marker across optimized JIT, no-opt JIT, and the
reference evaluator for core/evaluator-supported features, with clean exits and
no engine-fault markers.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE_MARKERS = (
    "AddressSanitizer",
    "LeakSanitizer",
    "UndefinedBehaviorSanitizer",
    "ThreadSanitizer",
    "[Nevaarize Core Panic]",
    "Fatal Runtime Error",
    "Fatal hardware trap",
    "Segmentation fault",
    "GC invariant violation",
    "JIT verifier",
    "terminate called",
)


def core_program() -> str:
    return """import stdlib string as s
import stdlib json as j

struct Pair { left, right }
function helper(a, b) {
    return (a + b) * 2
}
async function asyncDouble(x) {
    return x * 2
}

p = Pair(3, 4)
p.left = 5
if (p.left + p.right != 9) { print("[FAIL] core-struct") }
if (helper(2, 3) != 10) { print("[FAIL] core-function") }
if (s.toUpperCase("ok") != "OK") { print("[FAIL] core-string") }

arr = [1, 2, 3]
arr[0] = 7
mp = {"a": 1, "b": 2}
mp["c"] = 3
if (arr[0] != 7 or mp.has("c") != 1) { print("[FAIL] core-containers") }

sum = 0
for (i in Range(0, 5)) {
    if (i == 1) { continue }
    if (i == 4) { break }
    sum = sum + i
}
k = 0
while (k < 3) {
    k = k + 1
}
for (value in arr) {
    sum = sum + value
}
if (sum != 17) { print("[FAIL] core-loops", sum) }

arith = ((7 + 3) * 2 - 4) / 4
mod = 9 % 4
bits = ((1 & 3) | 4) ^ 2
shift = (1 << 3) >> 1
logic = 1 && 2
orLogic = 0 || 3
neg = -arith
notZero = !0
inv = ~5
cmp = (arith == 4) && (mod != 0) && (bits >= 0) && (shift > 0)
if (arith != 4 or mod != 1 or bits != 7 or shift != 4 or logic != 1 or orLogic != 1) {
    print("[FAIL] core-ops")
}
if (neg != -4 or notZero != 1 or inv != -6 or cmp != 1) { print("[FAIL] core-unary") }

caught = 0
try {
    if (arr.size() > 0) { throw "matrixThrow" }
} catch (err) {
    caught = 1
} finally {
    caught = caught + 1
}
if (caught != 2) { print("[FAIL] core-try") }

task = asyncDouble(21)
awaited = await task
parsed = j.ParseJSONString("{\\"x\\": 1}")
if (awaited != 42 or type(parsed) != 6) { print("[FAIL] core-async-json") }

floats = [1.0, 2.0]
mixed = [1.0, 2]
if (floats.sum() != 3.0 or mixed.sum() != 3.0) { print("[FAIL] core-array-numeric") }
if (floats.mean() != 1.5 or mixed.mean() != 1.5) { print("[FAIL] core-array-mean") }

emptyArr = []
emptyMap = {}
if (emptyArr.size() != 0 or emptyMap.size() != 0) { print("[FAIL] core-empty") } else { emptyChecked = 1 }
print("[PASS] matrix-core")
"""


def stdlib_pure_program() -> str:
    return """import stdlib string as s
import stdlib math as m
import stdlib crypto as c
import stdlib buffer as b
import stdlib json as j
import stdlib sync as syn
import stdlib harness as h

buf = b.create(8)
b.append(buf, "ab")
b.appendInt(buf, 42)
bufText = b.toString(buf)
b.free(buf)
if (s.byteLength(bufText) != 4) { print("[FAIL] buffer") }

joined = s.join(["alpha", "beta"], "|")
if (joined != "alpha|beta" or s.trim("  x  ") != "x") { print("[FAIL] string") }
parts = s.split("a,b,,c", ",")
if (parts.size() != 4 or s.replace("a-b", "-", "::") != "a::b") { print("[FAIL] split") }

if (m.Sqrt(16.0) != 4.0 or m.Abs(-3) != 3) { print("[FAIL] math") }
if (c.HexEncode("hi") != "6869" or c.SHA256Hex("abc") == "") { print("[FAIL] crypto") }
if (c.Base64Encode("hi") != "aGk=") { print("[FAIL] crypto-b64") }

doc = j.ParseJSONString("{\\"b\\": 2, \\"a\\": [true, null, 1.5]}")
if (j.IsValid(j.Stringify(doc)) != 1 or j.Tokenize("{\\"a\\": 1}").size() < 5) { print("[FAIL] json") }
stream = j.StreamCreate()
j.StreamFeed(stream, "{\\"x\\": 1}")
j.StreamFinish(stream)
if (j.StreamValue(stream)["x"] != 1) { print("[FAIL] json-stream") }
j.StreamFree(stream)

mutex = syn.mutexCreate()
syn.mutexLock(mutex)
if (syn.mutexIsLocked(mutex) != 1) { print("[FAIL] sync") }
syn.mutexUnlock(mutex)
syn.mutexFree(mutex)

h.metricSet("matrix_metric", 5)
if (h.metricGet("matrix_metric") != 5) { print("[FAIL] harness") }
h.metricReset()
print("[PASS] matrix-stdlib-pure")
"""


def stdlib_system_program() -> str:
    return """import stdlib system as sys
import stdlib time as t
import stdlib simd as simd

if (len(sys.args()) < 0) { print("[FAIL] system") }
if (t.millis() <= 0 or t.nanos() < 0) { print("[FAIL] time") }
if (len(simd.detect()) == 0) { print("[FAIL] simd") }
doubles = [1.0, 2.0, 3.5]
if (doubles.sum() != 6.5) { print("[FAIL] simd-sum") }
print("[PASS] matrix-stdlib-system")
"""


def stdlib_jit_modules_program() -> str:
    return """import stdlib csv as csv
import stdlib claw as claw
import stdlib http as http

rows = csv.ParseCSVString("a,b\\n\\"x\\ny\\",2\\n")
if (len(rows) != 2 or rows[1][0] != "x\\ny" or rows[1][1] != "2") { print("[FAIL] csv") }

dom = claw.CrawlString("<html><body><div class='item'>A</div><div class='item'>B</div></body></html>")
items = claw.Select(dom, ".item")
if (len(items) != 2) { print("[FAIL] claw", len(items)) }

parsed = http.Parse("{\\"k\\": 1}")
if (type(parsed) != 6 or parsed["k"] != 1) { print("[FAIL] http-parse") }
print("[PASS] matrix-stdlib-jit-modules")
"""


def net_program() -> str:
    return """import stdlib net as net

listener = net.tcpListen("127.0.0.1", 0)
port = net.localPort(listener)
client = net.tcpConnect("127.0.0.1", port)
accepted = net.tcpAccept(listener)
if (listener < 0 or client < 0 or accepted < 0) { print("[FAIL] net-open") }
sent = net.send(client, "ping")
if (sent != 4) { print("[FAIL] net-send") }
received = net.recv(accepted, 4)
if (received != "ping") { print("[FAIL] net-recv") }
net.close(client)
net.close(accepted)
net.close(listener)
print("[PASS] matrix-net")
"""


def import_file_program() -> tuple[str, str]:
    helper = """function addScaled(a, b) {
    return (a + b) * 2
}
"""
    source = """import "helper.nva" as helper

if (helper.addScaled(4, 5) != 18) { print("[FAIL] import-file") }
print("[PASS] matrix-import-file")
"""
    return helper, source


CASES = [
    ("core", core_program, ("jit", "no-opt", "eval"), None),
    ("stdlib-pure", stdlib_pure_program, ("jit", "no-opt", "eval"), None),
    ("stdlib-system", stdlib_system_program, ("jit", "no-opt", "eval"), None),
    ("stdlib-jit-modules", stdlib_jit_modules_program, ("jit", "no-opt"), None),
    ("net", net_program, ("jit", "no-opt", "eval"), None),
    ("import-file", None, ("jit", "no-opt", "eval"), import_file_program),
]


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize full grammar feature matrix")
    parser.add_argument("--bin", default="./bin/nevaarize")
    parser.add_argument("--modes", default="jit,no-opt,eval",
                        help="comma-separated execution modes to run (jit,no-opt,eval)")
    args = parser.parse_args()
    allowed_modes = {part.strip() for part in args.modes.split(",") if part.strip()}
    if not allowed_modes or not allowed_modes.issubset({"jit", "no-opt", "eval"}):
        print(f"[x] Invalid modes: {args.modes}", file=sys.stderr)
        return 1
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = ROOT / binary
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    mode_args = {"jit": [], "no-opt": ["--jit-no-opt"], "eval": ["--eval-oracle"]}
    total = 0
    passed = 0
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="nevaarize-grammar-") as tmp_dir:
        tmp = Path(tmp_dir)
        for name, source_fn, case_modes, builder in CASES:
            modes = tuple(mode for mode in case_modes if mode in allowed_modes)
            if builder is not None:
                helper_src, source = builder()
                (tmp / "helper.nva").write_text(helper_src, encoding="utf-8")
            else:
                source = source_fn()
            script = tmp / f"{name}.nva"
            script.write_text(source, encoding="utf-8")
            marker = f"[PASS] matrix-{name}"
            outputs = []
            for mode in modes:
                total += 1
                cmd = [str(binary), *mode_args[mode], str(script)]
                proc = subprocess.run(cmd, cwd=tmp, capture_output=True, text=True, timeout=30)
                combined = proc.stdout + "\n" + proc.stderr
                fault = next((m for m in ENGINE_MARKERS if m in combined), "")
                ok = proc.returncode == 0 and marker in proc.stdout and "[FAIL]" not in combined and not fault
                if ok:
                    passed += 1
                else:
                    failures.append(
                        f"{name} [{mode}] rc={proc.returncode} fault={fault!r} output={combined[-240:]!r}"
                    )
                outputs.append(proc.stdout)
            if len(outputs) == len(modes):
                total += 1
                parity = all(out == outputs[0] for out in outputs)
                if parity:
                    passed += 1
                else:
                    failures.append(f"{name}: output diverged across {modes}")

    # Mechanical source-token coverage check for all statement/expression families.
    combined_source = "\n".join(
        source_fn() if source_fn is not None else builder()[1]
        for _, source_fn, _, builder in CASES
        if source_fn is not None or builder is not None
    )
    required_fragments = [
        "struct ", "function ", "async function ", "import stdlib ", "import \"",
        "return ", "if (", "else", "for (", "while (", "break", "continue",
        "try {", "catch (", "finally {", "throw ", "await ",
        "[]", "{}", "[PASS]",
        "+", "-", "*", "/", "%", "==", "!=", "<", "<=", ">", ">=",
        "&&", "||", "&", "|", "^", "<<", ">>", "!", "~",
    ]
    missing = [frag for frag in required_fragments if frag not in combined_source]
    total += 1
    if missing:
        failures.append(f"grammar matrix missing source fragments: {missing}")
    else:
        passed += 1

    if failures:
        for failure in failures:
            print(f"[FAIL] grammar matrix: {failure}", file=sys.stderr)
        return 1
    print(f"[PASS] grammar matrix: {passed}/{total} checks passed across {len(CASES)} features")
    return 0


if __name__ == "__main__":
    sys.exit(main())
