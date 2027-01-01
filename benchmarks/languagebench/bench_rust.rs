// Rust Benchmark Suite
// Comparable to C++/Nevaarize benchmarks

use std::time::Instant;

fn bench_int() {
    let limit: i64 = 1_000_000_000;
    let start = Instant::now();
    let mut acc: i64 = 0;
    let mut i: i64 = 0;
    while i < limit {
        acc += i & 65535;
        i += 1;
    }
    let elapsed = start.elapsed().as_secs_f64();
    if acc != 32_767_142_566_656 {
        eprintln!("  [FAIL] verify intAdd expected=32767142566656 actual={}", acc);
        std::process::exit(1);
    }
    println!("  [PASS] verify intAdd = {}", acc);
    let ops = limit as f64 / elapsed;
    println!("  Integer Add     | {:>15.2} OPS/sec | {:.4}s", ops, elapsed);
}

fn bench_double() {
    let limit: i64 = 100_000_000;
    let start = Instant::now();
    let mut val: f64 = 0.0;
    let mut j: i64 = 0;
    while j < limit {
        val += 1.1;
        j += 1;
    }
    let elapsed = start.elapsed().as_secs_f64();
    if !(val > 109_999_000.0 && val < 110_001_000.0) {
        eprintln!("  [FAIL] verify doubleArith actual={}", val);
        std::process::exit(1);
    }
    println!("  [PASS] verify doubleArith");
    let ops = limit as f64 / elapsed;
    println!("  Double Arith    | {:>15.2} OPS/sec | {:.4}s", ops, elapsed);
}

fn bench_string() {
    let limit: i64 = 500_000;
    let start = Instant::now();
    let mut s = String::new();
    let mut i: i64 = 0;
    while i < limit {
        s.push('a');
        i += 1;
    }
    let elapsed = start.elapsed().as_secs_f64();
    if s.len() != 500_000 {
        eprintln!("  [FAIL] verify stringConcat len={}", s.len());
        std::process::exit(1);
    }
    println!("  [PASS] verify stringConcat = {}", s.len());
    let ops = limit as f64 / elapsed;
    println!("  String Concat   | {:>15.2} OPS/sec | {:.4}s", ops, elapsed);
}

fn bench_array() {
    let limit: i64 = 1_000_000;
    let start = Instant::now();
    let mut arr: Vec<i64> = Vec::new();
    let mut k: i64 = 0;
    while k < limit {
        arr.push(k);
        k += 1;
    }
    let elapsed = start.elapsed().as_secs_f64();
    if arr.len() != 1_000_000 || arr[999_999] != 999_999 {
        eprintln!("  [FAIL] verify arrayPush len={}", arr.len());
        std::process::exit(1);
    }
    println!("  [PASS] verify arrayPush = {}", arr.len());
    let ops = limit as f64 / elapsed;
    println!("  Array Push      | {:>15.2} OPS/sec | {:.4}s", ops, elapsed);
}

struct Obj {
    val: f64,
}

fn bench_struct() {
    let limit: i64 = 50_000_000;
    let start = Instant::now();
    let mut o = Obj { val: 0.0 };
    let mut total: f64 = 0.0;
    let mut i: i64 = 0;
    while i < limit {
        o.val = i as f64;
        total += o.val;
        i += 1;
    }
    let elapsed = start.elapsed().as_secs_f64();
    if total != 1_249_999_975_000_000.0 || o.val != 49_999_999.0 {
        eprintln!("  [FAIL] verify structAccess total={} field={}", total, o.val);
        std::process::exit(1);
    }
    println!("  [PASS] verify structAccess = {}", total);
    let ops = limit as f64 / elapsed;
    println!("  Struct Access   | {:>15.2} OPS/sec | {:.4}s", ops, elapsed);
}

fn main() {
    println!(">>> Rust Benchmark Suite <<<");
    println!("  -------------------------------------------------------------");
    println!("  Benchmark       |     Performance | Time");
    println!("  -------------------------------------------------------------");
    bench_int();
    bench_double();
    bench_string();
    bench_array();
    bench_struct();
    println!("  -------------------------------------------------------------");
    println!();
}
