#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <unistd.h>

using i64 = long long;
static constexpr i64 MOD = 1000003LL;
static constexpr int TARGET_COUNT = 4;

static i64 now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Solver {
    i64 op_noop(i64, i64) { return 0; }

    i64 op_int_mix(i64 n, i64 seed) {
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) {
            acc = (acc * 7 + (i % 97) + seed) % MOD;
        }
        return acc;
    }

    i64 op_int_divmod(i64 n, i64 seed) {
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) {
            i64 a = i * 37 + seed;
            i64 b = (i % 89) + 7;
            acc = (acc + a / b + a % b) % MOD;
        }
        return acc;
    }

    i64 op_float_ops(i64 n, i64) {
        double val = 0.0;
        for (i64 i = 0; i < n; i++) val += 1.5;
        return static_cast<i64>(val) % MOD;
    }

    i64 op_array_sum(i64 n, i64 seed) {
        std::vector<i64> arr(n);
        i64 sum = 0;
        for (i64 i = 0; i < n; i++) {
            arr[i] = (i * 3 + seed) % 101;
            sum = (sum + arr[i]) % MOD;
        }
        return sum;
    }

    i64 op_array_map(i64 n, i64 seed) {
        std::vector<i64> arr(n);
        for (i64 i = 0; i < n; i++) arr[i] = (i + seed) % 1000;
        i64 sum = 0;
        for (i64 i = 0; i < n; i++) {
            arr[i] = (arr[i] * 5 + 3) % MOD;
            sum = (sum + arr[i]) % MOD;
        }
        return sum;
    }

    i64 op_array_sort(i64 n, i64 seed) {
        std::vector<i64> arr(n);
        for (i64 i = 0; i < n; i++) arr[i] = (i * 73 + seed * 19) % 1009;
        for (i64 i = 1; i < n; i++) {
            i64 key = arr[i];
            i64 j = i - 1;
            while (j >= 0 && arr[j] > key) {
                arr[j + 1] = arr[j];
                j--;
            }
            arr[j + 1] = key;
        }
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) acc = (acc + arr[i] * (i % 13 + 1)) % MOD;
        return acc;
    }

    i64 op_array_matmul(i64 n, i64 seed) {
        std::vector<i64> a(n * n), b(n * n), c(n * n, 0);
        for (i64 i = 0; i < n; i++) {
            for (i64 j = 0; j < n; j++) {
                a[i * n + j] = (i * n + j + seed) % 17;
                b[i * n + j] = (i * 7 + j * 3 + seed) % 13;
            }
        }
        for (i64 i = 0; i < n; i++) {
            for (i64 k = 0; k < n; k++) {
                i64 av = a[i * n + k];
                for (i64 j = 0; j < n; j++) {
                    c[i * n + j] = (c[i * n + j] + av * b[k * n + j]) % MOD;
                }
            }
        }
        i64 acc = 0;
        for (i64 value : c) acc = (acc + value) % MOD;
        return acc;
    }

    i64 op_array_stencil(i64 n, i64 seed) {
        std::vector<i64> a(n), b(n);
        for (i64 i = 0; i < n; i++) a[i] = (i * 5 + seed) % 97;
        for (int pass = 0; pass < 4; pass++) {
            for (i64 i = 0; i < n; i++) {
                b[i] = (a[i] + a[(i + n - 1) % n] + a[(i + 1) % n]) % MOD;
            }
            a.swap(b);
        }
        i64 acc = 0;
        for (i64 value : a) acc = (acc + value) % MOD;
        return acc;
    }

    i64 op_string_append(i64 n, i64) {
        std::string s;
        s.reserve(static_cast<size_t>(n * 2));
        for (i64 i = 0; i < n; i++) s += "ab";
        i64 checksum = 5381;
        for (unsigned char c : s) checksum = (checksum * 33 + c) % MOD;
        return checksum;
    }

    i64 op_string_hash(i64 n, i64 seed) {
        i64 h = 5381;
        for (i64 i = 0; i < n; i++) {
            i64 byte = ((i * 17 + seed) % 26) + 65;
            h = (h * 33 + byte) % MOD;
        }
        return h;
    }

    i64 op_string_split_join(i64 n, i64) {
        std::string text;
        for (i64 i = 0; i < n; i++) {
            if (i > 0) text += ",";
            text += std::to_string(i);
        }
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            size_t comma = text.find(',', start);
            if (comma == std::string::npos) {
                parts.push_back(text.substr(start));
                break;
            }
            parts.push_back(text.substr(start, comma - start));
            start = comma + 1;
        }
        std::string joined;
        for (size_t i = 0; i < parts.size(); i++) {
            if (i > 0) joined += "|";
            joined += parts[i];
        }
        i64 checksum = 5381;
        for (unsigned char c : joined) checksum = (checksum * 33 + c) % MOD;
        return checksum;
    }

    i64 op_map_int(i64 n, i64 seed) {
        std::unordered_map<i64, i64> map;
        map.reserve(static_cast<size_t>(n) * 2);
        for (i64 i = 0; i < n; i++) map[i] = (i * 7 + seed) % 1000;
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) acc = (acc + map.at(i)) % MOD;
        return acc;
    }

    i64 op_map_string(i64 n, i64 seed) {
        std::unordered_map<std::string, i64> map;
        map.reserve(static_cast<size_t>(n) * 2);
        for (i64 i = 0; i < n; i++) map["k" + std::to_string(i)] = (i * 3 + seed) % 1000;
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) acc = (acc + map.at("k" + std::to_string(i))) % MOD;
        return acc;
    }

    i64 op_queue_ops(i64 n, i64 seed) {
        std::queue<i64> queue;
        for (i64 i = 0; i < n; i++) queue.push((i * 3 + seed) % 1000);
        i64 acc = 0;
        while (!queue.empty()) {
            acc = (acc + queue.front()) % MOD;
            queue.pop();
        }
        return acc;
    }

    i64 fib(i64 n) {
        if (n < 2) return n;
        return fib(n - 1) + fib(n - 2);
    }

    i64 op_control_fib(i64 n, i64) { return fib(n) % MOD; }

    i64 call_helper(i64 x, i64 seed) { return (x * 5 + seed + 1) % MOD; }
    i64 call_step(i64 x, i64 seed) { return call_helper(x, seed); }

    i64 op_control_call(i64 n, i64 seed) {
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) acc = call_step(acc, seed);
        return acc;
    }

    i64 op_alloc_churn(i64 n, i64) {
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) {
            std::vector<i64> tmp = {i % 7, i % 11, i % 13};
            acc = (acc + tmp[0] + tmp[1] + tmp[2]) % MOD;
        }
        return acc;
    }

    i64 op_algo_sieve(i64 n, i64) {
        std::vector<unsigned char> composite(static_cast<size_t>(n) + 1, 0);
        i64 count = 0;
        i64 sum_mod = 0;
        for (i64 i = 2; i <= n; i++) {
            if (!composite[static_cast<size_t>(i)]) {
                count++;
                sum_mod = (sum_mod + i) % MOD;
                if (i * i <= n) {
                    for (i64 j = i * i; j <= n; j += i) composite[static_cast<size_t>(j)] = 1;
                }
            }
        }
        return (count + sum_mod) % MOD;
    }

    i64 op_algo_knapsack(i64 n, i64 seed) {
        i64 capacity = n * 4;
        std::vector<i64> dp(static_cast<size_t>(capacity) + 1, 0);
        for (i64 i = 0; i < n; i++) {
            i64 weight = (i * 7 + seed) % 20 + 1;
            i64 value = (i * 13 + seed) % 50 + 1;
            for (i64 w = capacity; w >= weight; w--) {
                i64 cand = dp[static_cast<size_t>(w - weight)] + value;
                if (cand > dp[static_cast<size_t>(w)]) dp[static_cast<size_t>(w)] = cand;
            }
        }
        return dp[static_cast<size_t>(capacity)] % MOD;
    }

    i64 op_algo_lcs(i64 n, i64 seed) {
        std::vector<char> a(static_cast<size_t>(n)), b(static_cast<size_t>(n));
        for (i64 i = 0; i < n; i++) {
            a[static_cast<size_t>(i)] = static_cast<char>('A' + ((i * 7 + seed) % 4));
            b[static_cast<size_t>(i)] = static_cast<char>('A' + ((i * 11 + seed * 3) % 4));
        }
        std::vector<i64> prev(static_cast<size_t>(n) + 1, 0);
        std::vector<i64> cur(static_cast<size_t>(n) + 1, 0);
        for (i64 i = 1; i <= n; i++) {
            cur[0] = 0;
            for (i64 j = 1; j <= n; j++) {
                if (a[static_cast<size_t>(i - 1)] == b[static_cast<size_t>(j - 1)]) {
                    cur[static_cast<size_t>(j)] = prev[static_cast<size_t>(j - 1)] + 1;
                } else {
                    cur[static_cast<size_t>(j)] =
                        std::max(cur[static_cast<size_t>(j - 1)], prev[static_cast<size_t>(j)]);
                }
            }
            prev.swap(cur);
        }
        return prev[static_cast<size_t>(n)] % MOD;
    }

    i64 op_crypto_lcg(i64 n, i64 seed) {
        i64 state = seed + 1;
        i64 acc = 0;
        for (i64 i = 0; i < n; i++) {
            state = (state * 48271 + 1) % 2147483647LL;
            acc = (acc + state % MOD) % MOD;
        }
        return acc;
    }

    i64 op_io_file(i64 n, i64 seed) {
        std::string path = "/tmp/neva_bench_cpp_io_" + std::to_string(getpid()) + "_" +
                           std::to_string(seed) + ".tmp";
        std::string write_buf(static_cast<size_t>(n), '\0');
        for (i64 i = 0; i < n; i++) {
            write_buf[static_cast<size_t>(i)] =
                static_cast<char>('A' + ((i * 7 + seed) % 26));
        }
        {
            std::ofstream out(path, std::ios::binary);
            out.write(write_buf.data(), static_cast<std::streamsize>(write_buf.size()));
            if (!out) {
                std::cerr << "io_file write failed\n";
                std::exit(1);
            }
        }
        std::string read_buf(static_cast<size_t>(n), '\0');
        {
            std::ifstream in(path, std::ios::binary);
            in.read(read_buf.data(), static_cast<std::streamsize>(read_buf.size()));
            if (in.gcount() != static_cast<std::streamsize>(n)) {
                std::cerr << "io_file read length mismatch\n";
                std::exit(1);
            }
        }
        std::remove(path.c_str());
        i64 acc = 0;
        for (unsigned char c : read_buf) acc = (acc + c) % MOD;
        return (acc + static_cast<i64>(read_buf.size())) % MOD;
    }

    i64 op_thread_parallel(i64 n, i64 seed) {
        i64 results[TARGET_COUNT] = {0, 0, 0, 0};
        std::vector<std::thread> threads;
        for (int k = 0; k < TARGET_COUNT; k++) {
            threads.emplace_back([&, k]() {
                i64 acc = 0;
                for (i64 i = 0; i < n; i++) {
                    i64 value = (i * (k + 1) + seed) % 1000;
                    acc = (acc + value) % MOD;
                }
                results[k] = acc;
            });
        }
        for (auto &thread : threads) thread.join();
        i64 total = 0;
        for (i64 value : results) total = (total + value) % MOD;
        return total;
    }
};

static bool is_known_op(const std::string &op) {
    static const char *names[] = {
        "noop", "int_mix", "int_divmod", "float_ops", "array_sum", "array_map",
        "array_sort", "array_matmul", "array_stencil", "string_append",
        "string_hash", "string_split_join", "map_int", "map_string", "queue_ops",
        "control_fib", "control_call", "alloc_churn", "algo_sieve",
        "algo_knapsack", "algo_lcs", "crypto_lcg", "io_file", "thread_parallel",
    };
    for (const char *name : names) {
        if (op == name) return true;
    }
    return false;
}

static i64 run_op(Solver &solver, const std::string &op, i64 n, i64 seed) {
    if (op == "noop") return solver.op_noop(n, seed);
    if (op == "int_mix") return solver.op_int_mix(n, seed);
    if (op == "int_divmod") return solver.op_int_divmod(n, seed);
    if (op == "float_ops") return solver.op_float_ops(n, seed);
    if (op == "array_sum") return solver.op_array_sum(n, seed);
    if (op == "array_map") return solver.op_array_map(n, seed);
    if (op == "array_sort") return solver.op_array_sort(n, seed);
    if (op == "array_matmul") return solver.op_array_matmul(n, seed);
    if (op == "array_stencil") return solver.op_array_stencil(n, seed);
    if (op == "string_append") return solver.op_string_append(n, seed);
    if (op == "string_hash") return solver.op_string_hash(n, seed);
    if (op == "string_split_join") return solver.op_string_split_join(n, seed);
    if (op == "map_int") return solver.op_map_int(n, seed);
    if (op == "map_string") return solver.op_map_string(n, seed);
    if (op == "queue_ops") return solver.op_queue_ops(n, seed);
    if (op == "control_fib") return solver.op_control_fib(n, seed);
    if (op == "control_call") return solver.op_control_call(n, seed);
    if (op == "alloc_churn") return solver.op_alloc_churn(n, seed);
    if (op == "algo_sieve") return solver.op_algo_sieve(n, seed);
    if (op == "algo_knapsack") return solver.op_algo_knapsack(n, seed);
    if (op == "algo_lcs") return solver.op_algo_lcs(n, seed);
    if (op == "crypto_lcg") return solver.op_crypto_lcg(n, seed);
    if (op == "io_file") return solver.op_io_file(n, seed);
    if (op == "thread_parallel") return solver.op_thread_parallel(n, seed);
    std::cerr << "unknown op: " << op << "\n";
    std::exit(2);
}

int main() {
    Solver solver;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream input(line);
        std::string op;
        i64 n = 0, seed = 0;
        if (!(input >> op >> n >> seed)) continue;
        if (!is_known_op(op)) {
            std::cerr << "unknown op: " << op << "\n";
            return 2;
        }
        i64 warm = run_op(solver, op, n, seed);
        i64 start = now_ns();
        i64 checksum = run_op(solver, op, n, seed);
        i64 elapsed = now_ns() - start;
        if (elapsed <= 0) elapsed = 1;
        if (warm != checksum) {
            std::cerr << "warmup mismatch for " << op << "\n";
            return 1;
        }
        if (checksum < 0 || checksum >= MOD) {
            std::cerr << "checksum out of range for " << op << "\n";
            return 1;
        }
        std::cout << op << " " << n << " " << seed << " " << checksum << " "
                  << elapsed << "\n" << std::flush;
    }
    return 0;
}
