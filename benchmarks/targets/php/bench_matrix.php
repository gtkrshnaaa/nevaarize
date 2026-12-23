<?php
declare(strict_types=1);

const MOD = 1000003;

function op_noop(int $n, int $seed): int { return 0; }

function op_int_mix(int $n, int $seed): int {
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = ($acc * 7 + ($i % 97) + $seed) % MOD;
    }
    return $acc;
}

function op_int_divmod(int $n, int $seed): int {
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $a = $i * 37 + $seed;
        $b = ($i % 89) + 7;
        $acc = ($acc + intdiv($a, $b) + ($a % $b)) % MOD;
    }
    return $acc;
}

function op_float_ops(int $n, int $seed): int {
    $val = 0.0;
    for ($i = 0; $i < $n; $i++) {
        $val += 1.5;
    }
    return ((int)$val) % MOD;
}

function op_array_sum(int $n, int $seed): int {
    $arr = [];
    $sum = 0;
    for ($i = 0; $i < $n; $i++) {
        $value = ($i * 3 + $seed) % 101;
        $arr[$i] = $value;
        $sum = ($sum + $value) % MOD;
    }
    return $sum;
}

function op_array_map(int $n, int $seed): int {
    $arr = [];
    for ($i = 0; $i < $n; $i++) {
        $arr[$i] = ($i + $seed) % 1000;
    }
    $sum = 0;
    for ($i = 0; $i < $n; $i++) {
        $arr[$i] = ($arr[$i] * 5 + 3) % MOD;
        $sum = ($sum + $arr[$i]) % MOD;
    }
    return $sum;
}

function op_array_sort(int $n, int $seed): int {
    $arr = [];
    for ($i = 0; $i < $n; $i++) {
        $arr[$i] = ($i * 73 + $seed * 19) % 1009;
    }
    for ($i = 1; $i < $n; $i++) {
        $key = $arr[$i];
        $j = $i - 1;
        while ($j >= 0 && $arr[$j] > $key) {
            $arr[$j + 1] = $arr[$j];
            $j--;
        }
        $arr[$j + 1] = $key;
    }
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = ($acc + $arr[$i] * (($i % 13) + 1)) % MOD;
    }
    return $acc;
}

function op_array_matmul(int $n, int $seed): int {
    $cells = $n * $n;
    $a = [];
    $b = [];
    $c = array_fill(0, $cells, 0);
    for ($i = 0; $i < $n; $i++) {
        for ($j = 0; $j < $n; $j++) {
            $idx = $i * $n + $j;
            $a[$idx] = ($i * $n + $j + $seed) % 17;
            $b[$idx] = ($i * 7 + $j * 3 + $seed) % 13;
        }
    }
    for ($i = 0; $i < $n; $i++) {
        for ($k = 0; $k < $n; $k++) {
            $av = $a[$i * $n + $k];
            for ($j = 0; $j < $n; $j++) {
                $idx = $i * $n + $j;
                $c[$idx] = ($c[$idx] + $av * $b[$k * $n + $j]) % MOD;
            }
        }
    }
    $acc = 0;
    for ($idx = 0; $idx < $cells; $idx++) {
        $acc = ($acc + $c[$idx]) % MOD;
    }
    return $acc;
}

function op_array_stencil(int $n, int $seed): int {
    $a = [];
    $b = [];
    for ($i = 0; $i < $n; $i++) {
        $a[$i] = ($i * 5 + $seed) % 97;
    }
    for ($pass = 0; $pass < 4; $pass++) {
        for ($i = 0; $i < $n; $i++) {
            $left = $a[($i + $n - 1) % $n];
            $right = $a[($i + 1) % $n];
            $b[$i] = ($a[$i] + $left + $right) % MOD;
        }
        $tmp = $a;
        $a = $b;
        $b = $tmp;
    }
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = ($acc + $a[$i]) % MOD;
    }
    return $acc;
}

function op_string_append(int $n, int $seed): int {
    $s = "";
    for ($i = 0; $i < $n; $i++) {
        $s .= "ab";
    }
    $checksum = 5381;
    $len = strlen($s);
    for ($i = 0; $i < $len; $i++) {
        $checksum = ($checksum * 33 + ord($s[$i])) % MOD;
    }
    return $checksum;
}

function op_string_hash(int $n, int $seed): int {
    $h = 5381;
    for ($i = 0; $i < $n; $i++) {
        $byte = (($i * 17 + $seed) % 26) + 65;
        $h = ($h * 33 + $byte) % MOD;
    }
    return $h;
}

function op_string_split_join(int $n, int $seed): int {
    $parts = [];
    for ($i = 0; $i < $n; $i++) {
        $parts[] = (string)$i;
    }
    $text = implode(",", $parts);
    $split = explode(",", $text);
    $joined = implode("|", $split);
    $checksum = 5381;
    $len = strlen($joined);
    for ($i = 0; $i < $len; $i++) {
        $checksum = ($checksum * 33 + ord($joined[$i])) % MOD;
    }
    return $checksum;
}

function op_map_int(int $n, int $seed): int {
    $map = [];
    for ($i = 0; $i < $n; $i++) {
        $map[$i] = ($i * 7 + $seed) % 1000;
    }
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = ($acc + $map[$i]) % MOD;
    }
    return $acc;
}

function op_map_string(int $n, int $seed): int {
    $map = [];
    for ($i = 0; $i < $n; $i++) {
        $map["k" . $i] = ($i * 3 + $seed) % 1000;
    }
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = ($acc + $map["k" . $i]) % MOD;
    }
    return $acc;
}

function op_queue_ops(int $n, int $seed): int {
    $queue = [];
    for ($i = 0; $i < $n; $i++) {
        $queue[] = ($i * 3 + $seed) % 1000;
    }
    $acc = 0;
    $count = count($queue);
    for ($head = 0; $head < $count; $head++) {
        $acc = ($acc + $queue[$head]) % MOD;
    }
    return $acc;
}

function fib(int $n): int {
    if ($n < 2) return $n;
    return fib($n - 1) + fib($n - 2);
}

function op_control_fib(int $n, int $seed): int {
    return fib($n) % MOD;
}

function call_helper(int $x, int $seed): int {
    return ($x * 5 + $seed + 1) % MOD;
}

function call_step(int $x, int $seed): int {
    return call_helper($x, $seed);
}

function op_control_call(int $n, int $seed): int {
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $acc = call_step($acc, $seed);
    }
    return $acc;
}

function op_alloc_churn(int $n, int $seed): int {
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $tmp = [$i % 7, $i % 11, $i % 13];
        $acc = ($acc + $tmp[0] + $tmp[1] + $tmp[2]) % MOD;
    }
    return $acc;
}

function op_algo_sieve(int $n, int $seed): int {
    $composite = array_fill(0, $n + 1, 0);
    $count = 0;
    $sumMod = 0;
    for ($i = 2; $i <= $n; $i++) {
        if ($composite[$i] === 0) {
            $count++;
            $sumMod = ($sumMod + $i) % MOD;
            if ($i * $i <= $n) {
                for ($j = $i * $i; $j <= $n; $j += $i) {
                    $composite[$j] = 1;
                }
            }
        }
    }
    return ($count + $sumMod) % MOD;
}

function op_algo_knapsack(int $n, int $seed): int {
    $capacity = $n * 4;
    $dp = array_fill(0, $capacity + 1, 0);
    for ($i = 0; $i < $n; $i++) {
        $weight = (($i * 7 + $seed) % 20) + 1;
        $value = (($i * 13 + $seed) % 50) + 1;
        for ($w = $capacity; $w >= $weight; $w--) {
            $cand = $dp[$w - $weight] + $value;
            if ($cand > $dp[$w]) {
                $dp[$w] = $cand;
            }
        }
    }
    return $dp[$capacity] % MOD;
}

function op_algo_lcs(int $n, int $seed): int {
    $a = "";
    $b = "";
    for ($i = 0; $i < $n; $i++) {
        $a .= chr(65 + (($i * 7 + $seed) % 4));
        $b .= chr(65 + (($i * 11 + $seed * 3) % 4));
    }
    $prev = array_fill(0, $n + 1, 0);
    $cur = array_fill(0, $n + 1, 0);
    for ($i = 1; $i <= $n; $i++) {
        $cur[0] = 0;
        for ($j = 1; $j <= $n; $j++) {
            if ($a[$i - 1] === $b[$j - 1]) {
                $cur[$j] = $prev[$j - 1] + 1;
            } else {
                $left = $cur[$j - 1];
                $up = $prev[$j];
                $cur[$j] = $left > $up ? $left : $up;
            }
        }
        $tmp = $prev;
        $prev = $cur;
        $cur = $tmp;
    }
    return $prev[$n] % MOD;
}

function op_crypto_lcg(int $n, int $seed): int {
    $state = $seed + 1;
    $acc = 0;
    for ($i = 0; $i < $n; $i++) {
        $state = ($state * 48271 + 1) % 2147483647;
        $acc = ($acc + ($state % MOD)) % MOD;
    }
    return $acc;
}

function op_io_file(int $n, int $seed): int {
    $path = "/tmp/neva_bench_php_io_" . getmypid() . "_" . $seed . ".tmp";
    $buf = "";
    for ($i = 0; $i < $n; $i++) {
        $buf .= chr(65 + (($i * 7 + $seed) % 26));
    }
    if (file_put_contents($path, $buf) !== $n) {
        fwrite(STDERR, "io_file write failed\n");
        exit(1);
    }
    $read = file_get_contents($path);
    @unlink($path);
    if ($read === false || strlen($read) !== $n) {
        fwrite(STDERR, "io_file read length mismatch\n");
        exit(1);
    }
    $acc = 0;
    $bytes = unpack("C*", $read);
    foreach ($bytes as $byte) {
        $acc = ($acc + $byte) % MOD;
    }
    return ($acc + strlen($read)) % MOD;
}

function op_json_ops(int $n, int $seed): int {
    $items = [];
    for ($i = 0; $i < $n; $i++) {
        $items[] = $i;
    }
    $doc = json_encode(["seed" => $seed, "items" => $items]);
    $parsed = json_decode($doc, true);
    $sum = $parsed["seed"];
    foreach ($parsed["items"] as $value) {
        $sum = ($sum + $value) % MOD;
    }
    return $sum % MOD;
}

function run_op(string $op, int $n, int $seed): int {
    switch ($op) {
        case "noop": return op_noop($n, $seed);
        case "int_mix": return op_int_mix($n, $seed);
        case "int_divmod": return op_int_divmod($n, $seed);
        case "float_ops": return op_float_ops($n, $seed);
        case "array_sum": return op_array_sum($n, $seed);
        case "array_map": return op_array_map($n, $seed);
        case "array_sort": return op_array_sort($n, $seed);
        case "array_matmul": return op_array_matmul($n, $seed);
        case "array_stencil": return op_array_stencil($n, $seed);
        case "string_append": return op_string_append($n, $seed);
        case "string_hash": return op_string_hash($n, $seed);
        case "string_split_join": return op_string_split_join($n, $seed);
        case "map_int": return op_map_int($n, $seed);
        case "map_string": return op_map_string($n, $seed);
        case "queue_ops": return op_queue_ops($n, $seed);
        case "control_fib": return op_control_fib($n, $seed);
        case "control_call": return op_control_call($n, $seed);
        case "alloc_churn": return op_alloc_churn($n, $seed);
        case "algo_sieve": return op_algo_sieve($n, $seed);
        case "algo_knapsack": return op_algo_knapsack($n, $seed);
        case "algo_lcs": return op_algo_lcs($n, $seed);
        case "crypto_lcg": return op_crypto_lcg($n, $seed);
        case "io_file": return op_io_file($n, $seed);
        case "json_ops": return op_json_ops($n, $seed);
        default:
            fwrite(STDERR, "unknown op: " . $op . "\n");
            exit(2);
    }
}

$input = stream_get_contents(STDIN);
$lines = preg_split('/\r?\n/', $input);
$output = "";
foreach ($lines as $raw) {
    $line = trim($raw);
    if ($line === "") continue;
    $fields = preg_split('/\s+/', $line);
    if (count($fields) !== 3) continue;
    $op = $fields[0];
    $n = (int)$fields[1];
    $seed = (int)$fields[2];
    $warm = run_op($op, $n, $seed);
    $start = hrtime(true);
    $checksum = run_op($op, $n, $seed);
    $elapsed = hrtime(true) - $start;
    if ($elapsed <= 0) $elapsed = 1;
    if ($warm !== $checksum) {
        fwrite(STDERR, "warmup mismatch for " . $op . "\n");
        exit(1);
    }
    if ($checksum < 0 || $checksum >= MOD) {
        fwrite(STDERR, "checksum out of range for " . $op . "\n");
        exit(1);
    }
    $output .= $op . " " . $n . " " . $seed . " " . $checksum . " " . $elapsed . "\n";
}
echo $output;
