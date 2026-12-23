import sys
import time

class Obj:
    def __init__(self):
        self.val = 0

def print_header():
    print("  -------------------------------------------------------------")
    print(f"  {'Benchmark':<15} | {'Performance':>15} | Time")
    print("  -------------------------------------------------------------")

def print_result(name, ops, sec):
    ops_str = f"{ops:,.2f}"
    print(f"  {name:<15} | {ops_str:>15} OPS/sec | {sec:.4f}s")

def bench_int():
    limit = 1000000000
    start = time.time()
    acc = 0
    for i in range(limit):
        acc += i & 65535
    end = time.time()
    if acc != 32767142566656:
        print(f"  [FAIL] verify intAdd expected=32767142566656 actual={acc}", file=sys.stderr)
        raise SystemExit(1)
    print(f"  [PASS] verify intAdd = {acc}")
    sec = end - start
    ops = limit / sec
    print_result("Integer Add", ops, sec)

def bench_double():
    limit = 100000000
    val = 0.0
    start = time.time()
    for i in range(limit):
        val += 1.1
    end = time.time()
    if not (109999000.0 < val < 110001000.0):
        print(f"  [FAIL] verify doubleArith actual={val!r}", file=sys.stderr)
        raise SystemExit(1)
    print("  [PASS] verify doubleArith")
    sec = end - start
    ops = limit / sec
    print_result("Double Arith", ops, sec)

def bench_string():
    limit = 500000
    start = time.time()
    s = ""
    for i in range(limit):
        s += "a"
    end = time.time()
    if len(s) != 500000:
        print(f"  [FAIL] verify stringConcat len={len(s)}", file=sys.stderr)
        raise SystemExit(1)
    print(f"  [PASS] verify stringConcat = {len(s)}")
    sec = end - start
    ops = limit / sec
    print_result("String Concat", ops, sec)

def bench_array():
    limit = 1000000
    start = time.time()
    arr = []
    for i in range(limit):
        arr.append(i)
    end = time.time()
    if len(arr) != 1000000 or arr[-1] != 999999:
        print(f"  [FAIL] verify arrayPush len={len(arr)}", file=sys.stderr)
        raise SystemExit(1)
    print(f"  [PASS] verify arrayPush = {len(arr)}")
    sec = end - start
    ops = limit / sec
    print_result("Array Push", ops, sec)

def bench_struct():
    limit = 50000000
    o = Obj()
    total = 0
    start = time.time()
    for i in range(limit):
        o.val = i
        total += o.val
    end = time.time()
    if total != 1249999975000000 or o.val != 49999999:
        print(f"  [FAIL] verify structAccess total={total}", file=sys.stderr)
        raise SystemExit(1)
    print(f"  [PASS] verify structAccess = {total}")
    sec = end - start
    ops = limit / sec
    print_result("Struct Access", ops, sec)

if __name__ == "__main__":
    print(">>> Python 3 Benchmark Suite <<<")
    print_header()
    bench_int()
    bench_double()
    bench_string()
    bench_array()
    bench_struct()
    print("  -------------------------------------------------------------")
    print("")
