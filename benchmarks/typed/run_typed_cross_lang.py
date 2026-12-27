#!/usr/bin/env python3
"""Cross-language benchmark: Nevaarize static typed vs Nevaarize dynamic typed vs rival languages.

Measures warmed best-of-N execution time (ms) and peak RSS (KB) with exact checksum parity.
Targets:
  - nevaarize-typed   (G005 static typed annotations)
  - nevaarize-dynamic (legacy dynamic Nevaarize)
  - c, cpp, rust, zig, go, luajit, node
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NVA_BIN = ROOT / "bin" / "nevaarize"
OUT_JSON = ROOT / "benchmarks" / "typed" / "latest_results.json"

INT_N = int(os.environ.get("NVA_XL_INT_N", "50000000"))
FLOAT_N = int(os.environ.get("NVA_XL_FLOAT_N", "20000000"))
FIB_N = int(os.environ.get("NVA_XL_FIB_N", "37"))
STRUCT_N = int(os.environ.get("NVA_XL_STRUCT_N", "10000000"))


def _fib_expected(n: int) -> int:
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a

WORKLOADS = {
    "int_sum": {
        "expected": str(INT_N * (INT_N - 1) // 2),
        "nevaarize-dynamic": f"""
function run(n) {{
    acc = 0
    i = 0
    while (i < n) {{
        acc = acc + i
        i = i + 1
    }}
    return acc
}}
print(run({INT_N}))
""",
        "nevaarize-typed": f"""
function run(n: int): int {{
    acc = 0
    i = 0
    while (i < n) {{
        acc = acc + i
        i = i + 1
    }}
    return acc
}}
print(run({INT_N}))
""",
        "c": f"""
#include <stdio.h>
#include <stdint.h>
__attribute__((noinline)) int64_t run(int64_t n) {{
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) acc += i;
    return acc;
}}
int main(void) {{
    volatile int64_t n = {INT_N};
    printf("%lld\\n", (long long)run(n));
    return 0;
}}
""",
        "cpp": f"""
#include <cstdint>
#include <cstdio>
__attribute__((noinline)) int64_t run(int64_t n) {{
    int64_t acc = 0;
    for (int64_t i = 0; i < n; ++i) acc += i;
    return acc;
}}
int main() {{
    volatile int64_t n = {INT_N};
    std::printf("%lld\\n", static_cast<long long>(run(n)));
    return 0;
}}
""",
        "rust": f"""
#[inline(never)]
fn run(n: i64) -> i64 {{
    let mut acc: i64 = 0;
    let mut i: i64 = 0;
    while i < n {{
        acc += i;
        i += 1;
    }}
    acc
}}
fn main() {{
    let n = std::hint::black_box({INT_N}_i64);
    println!("{{}}", run(n));
}}
""",
        "go": f"""
package main
import "fmt"
func run(n int64) int64 {{
    var acc int64 = 0
    var i int64 = 0
    for i < n {{
        acc += i
        i++
    }}
    return acc
}}
func main() {{
    fmt.Println(run({INT_N}))
}}
""",
        "zig": f"""
const std = @import("std");
fn run(n: i64) i64 {{
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {{
        acc += i;
    }}
    return acc;
}}
pub fn main() !void {{
    var n: i64 = {INT_N};
    std.mem.doNotOptimizeAway(&n);
    std.debug.print("{{d}}\\n", .{{run(n)}});
}}
""",
        "luajit": f"""
local function run(n)
    local acc = 0
    local i = 0
    while i < n do
        acc = acc + i
        i = i + 1
    end
    return acc
end
print(string.format("%.0f", run({INT_N})))
""",
        "node": f"""
function run(n) {{
    let acc = 0;
    for (let i = 0; i < n; i++) acc += i;
    return acc;
}}
console.log(run({INT_N}));
""",
    },
    "fib_rec": {
        "expected": str(_fib_expected(FIB_N)),
        "nevaarize-dynamic": f"""
function fib(n) {{
    if (n <= 1) {{
        return n
    }}
    return fib(n - 1) + fib(n - 2)
}}
print(fib({FIB_N}))
""",
        "nevaarize-typed": f"""
function fib(n: int): int {{
    if (n <= 1) {{
        return n
    }}
    return fib(n - 1) + fib(n - 2)
}}
print(fib({FIB_N}))
""",
        "c": f"""
#include <stdio.h>
#include <stdint.h>
int64_t fib(int64_t n) {{
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}}
int main(void) {{
    volatile int64_t n = {FIB_N};
    printf("%lld\\n", (long long)fib(n));
    return 0;
}}
""",
        "cpp": f"""
#include <cstdint>
#include <cstdio>
int64_t fib(int64_t n) {{
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}}
int main() {{
    volatile int64_t n = {FIB_N};
    std::printf("%lld\\n", static_cast<long long>(fib(n)));
    return 0;
}}
""",
        "rust": f"""
fn fib(n: i64) -> i64 {{
    if n <= 1 {{ return n; }}
    fib(n - 1) + fib(n - 2)
}}
fn main() {{
    let n = std::hint::black_box({FIB_N}_i64);
    println!("{{}}", fib(n));
}}
""",
        "go": f"""
package main
import "fmt"
func fib(n int64) int64 {{
    if n <= 1 {{ return n }}
    return fib(n - 1) + fib(n - 2)
}}
func main() {{
    fmt.Println(fib({FIB_N}))
}}
""",
        "zig": f"""
const std = @import("std");
fn fib(n: i64) i64 {{
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}}
pub fn main() !void {{
    var n: i64 = {FIB_N};
    std.mem.doNotOptimizeAway(&n);
    std.debug.print("{{d}}\\n", .{{fib(n)}});
}}
""",
        "luajit": f"""
local function fib(n)
    if n <= 1 then return n end
    return fib(n - 1) + fib(n - 2)
end
print(fib({FIB_N}))
""",
        "node": f"""
function fib(n) {{
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}}
console.log(fib({FIB_N}));
""",
    },
    "struct_dot": {
        "expected": str(int(STRUCT_N * 14.5)) + ".0",
        "nevaarize-dynamic": f"""
struct Vec {{ x, y }}
function dot(a, b) {{
    return a.x * b.x + a.y * b.y
}}
a = Vec(1.5, 2.5)
b = Vec(3.0, 4.0)
acc = 0.0
i = 0
while (i < {STRUCT_N}) {{
    acc = acc + dot(a, b)
    i = i + 1
}}
print(acc)
""",
        "nevaarize-typed": f"""
struct Vec {{ x: float, y: float }}
function dot(a: Vec, b: Vec): float {{
    return a.x * b.x + a.y * b.y
}}
a: Vec = Vec(1.5, 2.5)
b: Vec = Vec(3.0, 4.0)
acc = 0.0
i = 0
while (i < {STRUCT_N}) {{
    acc = acc + dot(a, b)
    i = i + 1
}}
print(acc)
""",
        "c": f"""
#include <stdio.h>
typedef struct {{ double x; double y; }} Vec;
__attribute__((noinline)) double dot(Vec a, Vec b) {{
    return a.x * b.x + a.y * b.y;
}}
int main(void) {{
    Vec a = {{1.5, 2.5}};
    Vec b = {{3.0, 4.0}};
    double acc = 0.0;
    for (int i = 0; i < {STRUCT_N}; i++) acc += dot(a, b);
    printf("%.1f\\n", acc);
    return 0;
}}
""",
        "cpp": f"""
#include <cstdio>
struct Vec {{ double x; double y; }};
__attribute__((noinline)) double dot(const Vec& a, const Vec& b) {{
    return a.x * b.x + a.y * b.y;
}}
int main() {{
    Vec a{{1.5, 2.5}};
    Vec b{{3.0, 4.0}};
    double acc = 0.0;
    for (int i = 0; i < {STRUCT_N}; ++i) acc += dot(a, b);
    std::printf("%.1f\\n", acc);
    return 0;
}}
""",
        "rust": f"""
struct Vec2 {{ x: f64, y: f64 }}
#[inline(never)]
fn dot(a: &Vec2, b: &Vec2) -> f64 {{
    a.x * b.x + a.y * b.y
}}
fn main() {{
    let a = Vec2 {{ x: 1.5, y: 2.5 }};
    let b = Vec2 {{ x: 3.0, y: 4.0 }};
    let mut acc: f64 = 0.0;
    for _ in 0..{STRUCT_N} {{
        acc += dot(&a, &b);
    }}
    println!("{{:.1}}", acc);
}}
""",
        "go": f"""
package main
import "fmt"
type Vec struct {{ x, y float64 }}
func dot(a, b Vec) float64 {{
    return a.x*b.x + a.y*b.y
}}
func main() {{
    a := Vec{{1.5, 2.5}}
    b := Vec{{3.0, 4.0}}
    acc := 0.0
    for i := 0; i < {STRUCT_N}; i++ {{
        acc += dot(a, b)
    }}
    fmt.Printf("%.1f\\n", acc)
}}
""",
        "zig": f"""
const std = @import("std");
const Vec = struct {{ x: f64, y: f64 }};
fn dot(a: Vec, b: Vec) f64 {{
    return a.x * b.x + a.y * b.y;
}}
pub fn main() !void {{
    const a = Vec{{ .x = 1.5, .y = 2.5 }};
    const b = Vec{{ .x = 3.0, .y = 4.0 }};
    var acc: f64 = 0.0;
    var i: usize = 0;
    while (i < {STRUCT_N}) : (i += 1) {{
        acc += dot(a, b);
    }}
    std.debug.print("{{d:.1}}\\n", .{{acc}});
}}
""",
        "luajit": f"""
local function dot(a, b)
    return a.x * b.x + a.y * b.y
end
local a = {{ x = 1.5, y = 2.5 }}
local b = {{ x = 3.0, y = 4.0 }}
local acc = 0.0
for i = 1, {STRUCT_N} do
    acc = acc + dot(a, b)
end
print(string.format("%.1f", acc))
""",
        "node": f"""
function dot(a, b) {{
    return a.x * b.x + a.y * b.y;
}}
const a = {{ x: 1.5, y: 2.5 }};
const b = {{ x: 3.0, y: 4.0 }};
let acc = 0.0;
for (let i = 0; i < {STRUCT_N}; i++) acc += dot(a, b);
console.log(acc.toFixed(1));
""",
    },
}


def measure_cmd(cmd: list[str], runs: int = 5) -> tuple[str, float, int]:
    time_bin = shutil.which("time") or "/usr/bin/time"
    best_ms = float("inf")
    best_rss_kb = 0
    out_text = ""

    # Warmup
    subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=60)

    for _ in range(runs):
        full_cmd = [time_bin, "-v"] + cmd if os.path.exists(time_bin) else cmd
        t0 = time.perf_counter()
        proc = subprocess.run(full_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=60)
        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        if proc.returncode != 0:
            raise RuntimeError(f"cmd failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stderr}")
        out_text = proc.stdout.strip()
        if not out_text and proc.stderr.strip():
            # Zig debug.print writes to stderr; extract first line before GNU time output.
            first_line = proc.stderr.splitlines()[0].strip()
            if not first_line.startswith("Command being timed"):
                out_text = first_line
        rss = 0
        m = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", proc.stderr)
        if m:
            rss = int(m.group(1))
        if elapsed_ms < best_ms:
            best_ms = elapsed_ms
            best_rss_kb = rss
    return out_text, round(best_ms, 2), best_rss_kb


def build_target(lang: str, code: str, workdir: Path, name: str) -> list[str] | None:
    if lang in ("nevaarize-dynamic", "nevaarize-typed"):
        src = workdir / f"{name}_{lang}.nva"
        src.write_text(code.lstrip(), encoding="utf-8")
        return [str(NVA_BIN), str(src)]
    if lang == "c":
        if not shutil.which("gcc"):
            return None
        src = workdir / f"{name}.c"
        bin_p = workdir / f"{name}_c"
        src.write_text(code.lstrip(), encoding="utf-8")
        subprocess.run(["gcc", "-O3", "-march=x86-64-v2", str(src), "-o", str(bin_p)], check=True)
        return [str(bin_p)]
    if lang == "cpp":
        if not shutil.which("g++"):
            return None
        src = workdir / f"{name}.cpp"
        bin_p = workdir / f"{name}_cpp"
        src.write_text(code.lstrip(), encoding="utf-8")
        subprocess.run(["g++", "-O3", "-march=x86-64-v2", str(src), "-o", str(bin_p)], check=True)
        return [str(bin_p)]
    if lang == "rust":
        if not shutil.which("rustc"):
            return None
        src = workdir / f"{name}.rs"
        bin_p = workdir / f"{name}_rs"
        src.write_text(code.lstrip(), encoding="utf-8")
        subprocess.run(["rustc", "-O", "-C", "target-cpu=x86-64-v2", str(src), "-o", str(bin_p)], check=True)
        return [str(bin_p)]
    if lang == "go":
        if not shutil.which("go"):
            return None
        src = workdir / f"{name}.go"
        bin_p = workdir / f"{name}_go"
        src.write_text(code.lstrip(), encoding="utf-8")
        subprocess.run(["go", "build", "-o", str(bin_p), str(src)], check=True)
        return [str(bin_p)]
    if lang == "zig":
        if not shutil.which("zig"):
            return None
        src = workdir / f"{name}.zig"
        bin_p = workdir / f"{name}_zig"
        src.write_text(code.lstrip(), encoding="utf-8")
        subprocess.run(["zig", "build-exe", "-O", "ReleaseFast", str(src), f"-femit-bin={bin_p}"], check=True)
        return [str(bin_p)]
    if lang == "luajit":
        if not shutil.which("luajit"):
            return None
        src = workdir / f"{name}.lua"
        src.write_text(code.lstrip(), encoding="utf-8")
        return ["luajit", str(src)]
    if lang == "node":
        if not shutil.which("node"):
            return None
        src = workdir / f"{name}.js"
        src.write_text(code.lstrip(), encoding="utf-8")
        return ["node", str(src)]
    return None


def main() -> int:
    results: dict[str, dict[str, object]] = {}
    targets = ["nevaarize-typed", "nevaarize-dynamic", "c", "cpp", "rust", "zig", "go", "luajit", "node"]

    with tempfile.TemporaryDirectory(prefix="nva_typed_xl_") as td:
        workdir = Path(td)
        for wl_name, wl in WORKLOADS.items():
            expected = wl["expected"]
            print(f"\n=== Workload: {wl_name} (expected={expected}) ===")
            rows = []
            for lang in targets:
                try:
                    cmd = build_target(lang, wl[lang], workdir, wl_name)
                    if cmd is None:
                        print(f"  [SKIP] {lang}: compiler/runtime missing")
                        continue
                    out, ms, rss_kb = measure_cmd(cmd, runs=5)
                    ok = (out == expected)
                    rows.append({
                        "lang": lang,
                        "ms": ms,
                        "rss_kb": rss_kb,
                        "checksum": out,
                        "ok": ok,
                    })
                except Exception as exc:
                    print(f"  [ERR] {lang}: {exc}", file=sys.stderr)
            rows.sort(key=lambda r: (not r["ok"], r["ms"]))
            for idx, r in enumerate(rows, 1):
                mark = "OK" if r["ok"] else "MISMATCH"
                print(f"  #{idx:<2} {r['lang']:<18} {r['ms']:>8.2f} ms  RSS={r['rss_kb']:>6} KB  [{mark}] checksum={r['checksum']}")
            results[wl_name] = {"expected": expected, "rows": rows}

    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print(f"\n[SAVED] {OUT_JSON}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
