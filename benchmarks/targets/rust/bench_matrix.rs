use std::collections::{HashMap, VecDeque};
use std::io::{self, BufRead, Write};
use std::time::Instant;

const MOD: i64 = 1000003;
const TARGET_COUNT: i64 = 4;

fn now_ns(start: Instant) -> i64 {
    let elapsed = start.elapsed().as_nanos() as i64;
    if elapsed <= 0 { 1 } else { elapsed }
}

fn op_noop(_n: i64, _seed: i64) -> i64 { 0 }

fn op_int_mix(n: i64, seed: i64) -> i64 {
    let mut acc: i64 = 0;
    for i in 0..n {
        acc = (acc * 7 + (i % 97) + seed) % MOD;
    }
    acc
}

fn op_int_divmod(n: i64, seed: i64) -> i64 {
    let mut acc: i64 = 0;
    for i in 0..n {
        let a = i * 37 + seed;
        let b = (i % 89) + 7;
        acc = (acc + a / b + a % b) % MOD;
    }
    acc
}

fn op_float_ops(n: i64, _seed: i64) -> i64 {
    let mut val: f64 = 0.0;
    for _ in 0..n {
        val += 1.5;
    }
    (val as i64) % MOD
}

fn op_array_sum(n: i64, seed: i64) -> i64 {
    let mut arr = Vec::with_capacity(n as usize);
    let mut sum: i64 = 0;
    for i in 0..n {
        let value = (i * 3 + seed) % 101;
        arr.push(value);
        sum = (sum + value) % MOD;
    }
    sum + (arr.len() as i64 * 0)
}

fn op_array_map(n: i64, seed: i64) -> i64 {
    let mut arr = Vec::with_capacity(n as usize);
    for i in 0..n {
        arr.push((i + seed) % 1000);
    }
    let mut sum: i64 = 0;
    for i in 0..n {
        arr[i as usize] = (arr[i as usize] * 5 + 3) % MOD;
        sum = (sum + arr[i as usize]) % MOD;
    }
    sum
}

fn op_array_sort(n: i64, seed: i64) -> i64 {
    let mut arr = Vec::with_capacity(n as usize);
    for i in 0..n {
        arr.push((i * 73 + seed * 19) % 1009);
    }
    let len = arr.len();
    for i in 1..len {
        let key = arr[i];
        let mut j = i as i64 - 1;
        while j >= 0 && arr[j as usize] > key {
            arr[(j + 1) as usize] = arr[j as usize];
            j -= 1;
        }
        arr[(j + 1) as usize] = key;
    }
    let mut acc: i64 = 0;
    for i in 0..len {
        acc = (acc + arr[i] * ((i as i64) % 13 + 1)) % MOD;
    }
    acc
}

fn op_array_matmul(n: i64, seed: i64) -> i64 {
    let cells = (n * n) as usize;
    let mut a = vec![0i64; cells];
    let mut b = vec![0i64; cells];
    let mut c = vec![0i64; cells];
    for i in 0..n {
        for j in 0..n {
            let idx = (i * n + j) as usize;
            a[idx] = (i * n + j + seed) % 17;
            b[idx] = (i * 7 + j * 3 + seed) % 13;
        }
    }
    for i in 0..n {
        for k in 0..n {
            let av = a[(i * n + k) as usize];
            for j in 0..n {
                let idx = (i * n + j) as usize;
                c[idx] = (c[idx] + av * b[(k * n + j) as usize]) % MOD;
            }
        }
    }
    let mut acc: i64 = 0;
    for value in c {
        acc = (acc + value) % MOD;
    }
    acc
}

fn op_array_stencil(n: i64, seed: i64) -> i64 {
    let mut a = vec![0i64; n as usize];
    let mut b = vec![0i64; n as usize];
    for i in 0..n {
        a[i as usize] = (i * 5 + seed) % 97;
    }
    for _ in 0..4 {
        for i in 0..n {
            let left = a[((i + n - 1) % n) as usize];
            let right = a[((i + 1) % n) as usize];
            b[i as usize] = (a[i as usize] + left + right) % MOD;
        }
        std::mem::swap(&mut a, &mut b);
    }
    let mut acc: i64 = 0;
    for value in a {
        acc = (acc + value) % MOD;
    }
    acc
}

fn op_string_append(n: i64, _seed: i64) -> i64 {
    let mut s = String::with_capacity((n * 2) as usize);
    for _ in 0..n {
        s.push_str("ab");
    }
    let mut checksum: i64 = 5381;
    for byte in s.as_bytes() {
        checksum = (checksum * 33 + *byte as i64) % MOD;
    }
    checksum
}

fn op_string_hash(n: i64, seed: i64) -> i64 {
    let mut h: i64 = 5381;
    for i in 0..n {
        let byte = ((i * 17 + seed) % 26) + 65;
        h = (h * 33 + byte) % MOD;
    }
    h
}

fn op_string_split_join(n: i64, _seed: i64) -> i64 {
    let mut parts_text = String::new();
    for i in 0..n {
        if i > 0 {
            parts_text.push(',');
        }
        parts_text.push_str(&i.to_string());
    }
    let parts: Vec<&str> = parts_text.split(',').collect();
    let joined = parts.join("|");
    let mut checksum: i64 = 5381;
    for byte in joined.as_bytes() {
        checksum = (checksum * 33 + *byte as i64) % MOD;
    }
    checksum
}

fn op_map_int(n: i64, seed: i64) -> i64 {
    let mut map: HashMap<i64, i64> = HashMap::with_capacity(n as usize * 2);
    for i in 0..n {
        map.insert(i, (i * 7 + seed) % 1000);
    }
    let mut acc: i64 = 0;
    for i in 0..n {
        let value = *map.get(&i).expect("map_int lookup failed");
        acc = (acc + value) % MOD;
    }
    acc
}

fn op_map_string(n: i64, seed: i64) -> i64 {
    let mut map: HashMap<String, i64> = HashMap::with_capacity(n as usize * 2);
    for i in 0..n {
        map.insert(format!("k{}", i), (i * 3 + seed) % 1000);
    }
    let mut acc: i64 = 0;
    for i in 0..n {
        let key = format!("k{}", i);
        let value = *map.get(&key).expect("map_string lookup failed");
        acc = (acc + value) % MOD;
    }
    acc
}

fn op_queue_ops(n: i64, seed: i64) -> i64 {
    let mut queue: VecDeque<i64> = VecDeque::with_capacity(n as usize);
    for i in 0..n {
        queue.push_back((i * 3 + seed) % 1000);
    }
    let mut acc: i64 = 0;
    while let Some(value) = queue.pop_front() {
        acc = (acc + value) % MOD;
    }
    acc
}

fn fib(n: i64) -> i64 {
    if n < 2 {
        return n;
    }
    fib(n - 1) + fib(n - 2)
}

fn op_control_fib(n: i64, _seed: i64) -> i64 {
    fib(n) % MOD
}

fn call_helper(x: i64, seed: i64) -> i64 {
    (x * 5 + seed + 1) % MOD
}

fn call_step(x: i64, seed: i64) -> i64 {
    call_helper(x, seed)
}

fn op_control_call(n: i64, seed: i64) -> i64 {
    let mut acc: i64 = 0;
    for _ in 0..n {
        acc = call_step(acc, seed);
    }
    acc
}

fn op_alloc_churn(n: i64, _seed: i64) -> i64 {
    let mut acc: i64 = 0;
    for i in 0..n {
        let tmp = vec![i % 7, i % 11, i % 13];
        acc = (acc + tmp[0] + tmp[1] + tmp[2]) % MOD;
    }
    acc
}

fn op_algo_sieve(n: i64, _seed: i64) -> i64 {
    let mut composite = vec![false; n as usize + 1];
    let mut count: i64 = 0;
    let mut sum_mod: i64 = 0;
    for i in 2..=n {
        if !composite[i as usize] {
            count += 1;
            sum_mod = (sum_mod + i) % MOD;
            if i * i <= n {
                let mut j = i * i;
                while j <= n {
                    composite[j as usize] = true;
                    j += i;
                }
            }
        }
    }
    (count + sum_mod) % MOD
}

fn op_algo_knapsack(n: i64, seed: i64) -> i64 {
    let capacity = n * 4;
    let mut dp = vec![0i64; capacity as usize + 1];
    for i in 0..n {
        let weight = (i * 7 + seed) % 20 + 1;
        let value = (i * 13 + seed) % 50 + 1;
        let mut w = capacity;
        while w >= weight {
            let cand = dp[(w - weight) as usize] + value;
            if cand > dp[w as usize] {
                dp[w as usize] = cand;
            }
            w -= 1;
        }
    }
    dp[capacity as usize] % MOD
}

fn op_algo_lcs(n: i64, seed: i64) -> i64 {
    let mut a = vec![0u8; n as usize];
    let mut b = vec![0u8; n as usize];
    for i in 0..n {
        a[i as usize] = (b'A' + ((i * 7 + seed) % 4) as u8) as u8;
        b[i as usize] = (b'A' + ((i * 11 + seed * 3) % 4) as u8) as u8;
    }
    let mut prev = vec![0i64; n as usize + 1];
    let mut cur = vec![0i64; n as usize + 1];
    for i in 1..=n {
        cur[0] = 0;
        for j in 1..=n {
            if a[(i - 1) as usize] == b[(j - 1) as usize] {
                cur[j as usize] = prev[(j - 1) as usize] + 1;
            } else {
                cur[j as usize] = cur[(j - 1) as usize].max(prev[j as usize]);
            }
        }
        std::mem::swap(&mut prev, &mut cur);
    }
    prev[n as usize] % MOD
}

fn op_crypto_lcg(n: i64, seed: i64) -> i64 {
    let mut state = seed + 1;
    let mut acc: i64 = 0;
    for _ in 0..n {
        state = (state * 48271 + 1) % 2147483647;
        acc = (acc + state % MOD) % MOD;
    }
    acc
}

fn op_io_file(n: i64, seed: i64) -> i64 {
    let path = format!("/tmp/neva_bench_rs_io_{}_{}.tmp", std::process::id(), seed);
    let mut buf = vec![0u8; n as usize];
    for i in 0..n {
        buf[i as usize] = (b'A' + ((i * 7 + seed) % 26) as u8) as u8;
    }
    std::fs::write(&path, &buf).expect("io_file write failed");
    let read = std::fs::read(&path).expect("io_file read failed");
    let _ = std::fs::remove_file(&path);
    if read.len() != n as usize {
        eprintln!("io_file read length mismatch");
        std::process::exit(1);
    }
    let mut acc: i64 = 0;
    for byte in &read {
        acc = (acc + *byte as i64) % MOD;
    }
    (acc + read.len() as i64) % MOD
}

fn op_thread_parallel(n: i64, seed: i64) -> i64 {
    let mut handles = Vec::new();
    for k in 0..TARGET_COUNT {
        handles.push(std::thread::spawn(move || {
            let mut acc: i64 = 0;
            for i in 0..n {
                let value = (i * (k + 1) + seed) % 1000;
                acc = (acc + value) % MOD;
            }
            acc
        }));
    }
    let mut total: i64 = 0;
    for handle in handles {
        total = (total + handle.join().expect("worker panicked")) % MOD;
    }
    total
}

fn run_op(op: &str, n: i64, seed: i64) -> i64 {
    match op {
        "noop" => op_noop(n, seed),
        "int_mix" => op_int_mix(n, seed),
        "int_divmod" => op_int_divmod(n, seed),
        "float_ops" => op_float_ops(n, seed),
        "array_sum" => op_array_sum(n, seed),
        "array_map" => op_array_map(n, seed),
        "array_sort" => op_array_sort(n, seed),
        "array_matmul" => op_array_matmul(n, seed),
        "array_stencil" => op_array_stencil(n, seed),
        "string_append" => op_string_append(n, seed),
        "string_hash" => op_string_hash(n, seed),
        "string_split_join" => op_string_split_join(n, seed),
        "map_int" => op_map_int(n, seed),
        "map_string" => op_map_string(n, seed),
        "queue_ops" => op_queue_ops(n, seed),
        "control_fib" => op_control_fib(n, seed),
        "control_call" => op_control_call(n, seed),
        "alloc_churn" => op_alloc_churn(n, seed),
        "algo_sieve" => op_algo_sieve(n, seed),
        "algo_knapsack" => op_algo_knapsack(n, seed),
        "algo_lcs" => op_algo_lcs(n, seed),
        "crypto_lcg" => op_crypto_lcg(n, seed),
        "io_file" => op_io_file(n, seed),
        "thread_parallel" => op_thread_parallel(n, seed),
        _ => {
            eprintln!("unknown op: {}", op);
            std::process::exit(2);
        }
    }
}

fn main() {
    let stdin = io::stdin();
    let stdout = io::stdout();
    let mut out = stdout.lock();
    for line in stdin.lock().lines() {
        let line = match line {
            Ok(value) => value,
            Err(_) => break,
        };
        let fields: Vec<&str> = line.split_whitespace().collect();
        if fields.len() != 3 {
            continue;
        }
        let op = fields[0];
        let n: i64 = fields[1].parse().expect("invalid n");
        let seed: i64 = fields[2].parse().expect("invalid seed");
        let warm = run_op(op, n, seed);
        let start = Instant::now();
        let checksum = run_op(op, n, seed);
        let elapsed = now_ns(start);
        if warm != checksum {
            eprintln!("warmup mismatch for {}", op);
            std::process::exit(1);
        }
        if !(0..MOD).contains(&checksum) {
            eprintln!("checksum out of range for {}", op);
            std::process::exit(1);
        }
        writeln!(out, "{} {} {} {} {}", op, n, seed, checksum, elapsed).expect("stdout write failed");
        out.flush().expect("stdout flush failed");
    }
}
