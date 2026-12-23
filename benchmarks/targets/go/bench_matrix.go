package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"strconv"
	"strings"
	"sync"
	"time"
)

const mod int64 = 1000003
const targetCount int64 = 4

func noop(n, seed int64) int64 { return 0 }

func intMix(n, seed int64) int64 {
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		acc = (acc*7 + (i % 97) + seed) % mod
	}
	return acc
}

func intDivmod(n, seed int64) int64 {
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		a := i*37 + seed
		b := (i % 89) + 7
		acc = (acc + a/b + a%b) % mod
	}
	return acc
}

func floatOps(n, seed int64) int64 {
	var val float64 = 0.0
	for i := int64(0); i < n; i++ {
		val += 1.5
	}
	return int64(val) % mod
}

func arraySum(n, seed int64) int64 {
	arr := make([]int64, n)
	var sum int64 = 0
	for i := int64(0); i < n; i++ {
		arr[i] = (i*3 + seed) % 101
		sum = (sum + arr[i]) % mod
	}
	return sum
}

func arrayMap(n, seed int64) int64 {
	arr := make([]int64, n)
	for i := int64(0); i < n; i++ {
		arr[i] = (i + seed) % 1000
	}
	var sum int64 = 0
	for i := int64(0); i < n; i++ {
		arr[i] = (arr[i]*5 + 3) % mod
		sum = (sum + arr[i]) % mod
	}
	return sum
}

func arraySort(n, seed int64) int64 {
	arr := make([]int64, n)
	for i := int64(0); i < n; i++ {
		arr[i] = (i*73 + seed*19) % 1009
	}
	for i := int64(1); i < n; i++ {
		key := arr[i]
		j := i - 1
		for j >= 0 && arr[j] > key {
			arr[j+1] = arr[j]
			j--
		}
		arr[j+1] = key
	}
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		acc = (acc + arr[i]*(i%13+1)) % mod
	}
	return acc
}

func arrayMatmul(n, seed int64) int64 {
	cells := n * n
	a := make([]int64, cells)
	b := make([]int64, cells)
	c := make([]int64, cells)
	for i := int64(0); i < n; i++ {
		for j := int64(0); j < n; j++ {
			idx := i*n + j
			a[idx] = (i*n + j + seed) % 17
			b[idx] = (i*7 + j*3 + seed) % 13
		}
	}
	for i := int64(0); i < n; i++ {
		for k := int64(0); k < n; k++ {
			av := a[i*n+k]
			for j := int64(0); j < n; j++ {
				idx := i*n + j
				c[idx] = (c[idx] + av*b[k*n+j]) % mod
			}
		}
	}
	var acc int64 = 0
	for _, value := range c {
		acc = (acc + value) % mod
	}
	return acc
}

func arrayStencil(n, seed int64) int64 {
	a := make([]int64, n)
	b := make([]int64, n)
	for i := int64(0); i < n; i++ {
		a[i] = (i*5 + seed) % 97
	}
	for pass := 0; pass < 4; pass++ {
		for i := int64(0); i < n; i++ {
			left := a[(i+n-1)%n]
			right := a[(i+1)%n]
			b[i] = (a[i] + left + right) % mod
		}
		a, b = b, a
	}
	var acc int64 = 0
	for _, value := range a {
		acc = (acc + value) % mod
	}
	return acc
}

func stringAppend(n, seed int64) int64 {
	var builder strings.Builder
	builder.Grow(int(n * 2))
	for i := int64(0); i < n; i++ {
		builder.WriteString("ab")
	}
	checksum := int64(5381)
	for _, b := range []byte(builder.String()) {
		checksum = (checksum*33 + int64(b)) % mod
	}
	return checksum
}

func stringHash(n, seed int64) int64 {
	var h int64 = 5381
	for i := int64(0); i < n; i++ {
		byteVal := ((i*17 + seed) % 26) + 65
		h = (h*33 + byteVal) % mod
	}
	return h
}

func stringSplitJoin(n, seed int64) int64 {
	parts := make([]string, n)
	for i := int64(0); i < n; i++ {
		parts[i] = strconv.FormatInt(i, 10)
	}
	text := strings.Join(parts, ",")
	splitParts := strings.Split(text, ",")
	joined := strings.Join(splitParts, "|")
	checksum := int64(5381)
	for _, b := range []byte(joined) {
		checksum = (checksum*33 + int64(b)) % mod
	}
	return checksum
}

func mapInt(n, seed int64) int64 {
	m := make(map[int64]int64, n)
	for i := int64(0); i < n; i++ {
		m[i] = (i*7 + seed) % 1000
	}
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		acc = (acc + m[i]) % mod
	}
	return acc
}

func mapString(n, seed int64) int64 {
	m := make(map[string]int64, n)
	for i := int64(0); i < n; i++ {
		m["k"+strconv.FormatInt(i, 10)] = (i*3 + seed) % 1000
	}
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		acc = (acc + m["k"+strconv.FormatInt(i, 10)]) % mod
	}
	return acc
}

func queueOps(n, seed int64) int64 {
	queue := make([]int64, 0, n)
	for i := int64(0); i < n; i++ {
		queue = append(queue, (i*3+seed)%1000)
	}
	var acc int64 = 0
	head := 0
	for head < len(queue) {
		acc = (acc + queue[head]) % mod
		head++
	}
	return acc
}

func fib(n int64) int64 {
	if n < 2 {
		return n
	}
	return fib(n-1) + fib(n-2)
}

func controlFib(n, seed int64) int64 { return fib(n) % mod }

func callHelper(x, seed int64) int64 { return (x*5 + seed + 1) % mod }
func callStep(x, seed int64) int64   { return callHelper(x, seed) }

func controlCall(n, seed int64) int64 {
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		acc = callStep(acc, seed)
	}
	return acc
}

func allocChurn(n, seed int64) int64 {
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		tmp := []int64{i % 7, i % 11, i % 13}
		acc = (acc + tmp[0] + tmp[1] + tmp[2]) % mod
	}
	return acc
}

func algoSieve(n, seed int64) int64 {
	composite := make([]bool, n+1)
	var count int64 = 0
	var sumMod int64 = 0
	for i := int64(2); i <= n; i++ {
		if !composite[i] {
			count++
			sumMod = (sumMod + i) % mod
			if i*i <= n {
				for j := i * i; j <= n; j += i {
					composite[j] = true
				}
			}
		}
	}
	return (count + sumMod) % mod
}

func algoKnapsack(n, seed int64) int64 {
	capacity := n * 4
	dp := make([]int64, capacity+1)
	for i := int64(0); i < n; i++ {
		weight := (i*7+seed)%20 + 1
		value := (i*13+seed)%50 + 1
		for w := capacity; w >= weight; w-- {
			cand := dp[w-weight] + value
			if cand > dp[w] {
				dp[w] = cand
			}
		}
	}
	return dp[capacity] % mod
}

func algoLcs(n, seed int64) int64 {
	a := make([]byte, n)
	b := make([]byte, n)
	for i := int64(0); i < n; i++ {
		a[i] = byte('A' + ((i*7 + seed) % 4))
		b[i] = byte('A' + ((i*11 + seed*3) % 4))
	}
	prev := make([]int64, n+1)
	cur := make([]int64, n+1)
	for i := int64(1); i <= n; i++ {
		cur[0] = 0
		for j := int64(1); j <= n; j++ {
			if a[i-1] == b[j-1] {
				cur[j] = prev[j-1] + 1
			} else {
				left := cur[j-1]
				up := prev[j]
				if left > up {
					cur[j] = left
				} else {
					cur[j] = up
				}
			}
		}
		prev, cur = cur, prev
	}
	return prev[n] % mod
}

func cryptoLcg(n, seed int64) int64 {
	state := seed + 1
	var acc int64 = 0
	for i := int64(0); i < n; i++ {
		state = (state*48271 + 1) % 2147483647
		acc = (acc + state%mod) % mod
	}
	return acc
}

func ioFile(n, seed int64) int64 {
	path := fmt.Sprintf("/tmp/neva_bench_go_io_%d_%d.tmp", os.Getpid(), seed)
	buf := make([]byte, n)
	for i := int64(0); i < n; i++ {
		buf[i] = byte('A' + ((i*7 + seed) % 26))
	}
	if err := os.WriteFile(path, buf, 0600); err != nil {
		panic(err)
	}
	read, err := os.ReadFile(path)
	if err != nil {
		panic(err)
	}
	_ = os.Remove(path)
	if int64(len(read)) != n {
		panic("io_file read length mismatch")
	}
	var acc int64 = 0
	for _, c := range read {
		acc = (acc + int64(c)) % mod
	}
	return (acc + int64(len(read))) % mod
}

func jsonOps(n, seed int64) int64 {
	items := make([]int64, n)
	for i := int64(0); i < n; i++ {
		items[i] = i
	}
	doc, err := json.Marshal(map[string]interface{}{"seed": seed, "items": items})
	if err != nil {
		panic(err)
	}
	var parsed struct {
		Seed  int64   `json:"seed"`
		Items []int64 `json:"items"`
	}
	if err := json.Unmarshal(doc, &parsed); err != nil {
		panic(err)
	}
	sum := parsed.Seed
	for _, value := range parsed.Items {
		sum = (sum + value) % mod
	}
	return sum % mod
}

func threadParallel(n, seed int64) int64 {
	results := make([]int64, targetCount)
	var wg sync.WaitGroup
	for k := int64(0); k < targetCount; k++ {
		wg.Add(1)
		go func(worker int64) {
			defer wg.Done()
			var acc int64 = 0
			for i := int64(0); i < n; i++ {
				value := (i*(worker+1) + seed) % 1000
				acc = (acc + value) % mod
			}
			results[worker] = acc
		}(k)
	}
	wg.Wait()
	var total int64 = 0
	for _, value := range results {
		total = (total + value) % mod
	}
	return total
}

func runOp(op string, n, seed int64) int64 {
	switch op {
	case "noop":
		return noop(n, seed)
	case "int_mix":
		return intMix(n, seed)
	case "int_divmod":
		return intDivmod(n, seed)
	case "float_ops":
		return floatOps(n, seed)
	case "array_sum":
		return arraySum(n, seed)
	case "array_map":
		return arrayMap(n, seed)
	case "array_sort":
		return arraySort(n, seed)
	case "array_matmul":
		return arrayMatmul(n, seed)
	case "array_stencil":
		return arrayStencil(n, seed)
	case "string_append":
		return stringAppend(n, seed)
	case "string_hash":
		return stringHash(n, seed)
	case "string_split_join":
		return stringSplitJoin(n, seed)
	case "map_int":
		return mapInt(n, seed)
	case "map_string":
		return mapString(n, seed)
	case "queue_ops":
		return queueOps(n, seed)
	case "control_fib":
		return controlFib(n, seed)
	case "control_call":
		return controlCall(n, seed)
	case "alloc_churn":
		return allocChurn(n, seed)
	case "algo_sieve":
		return algoSieve(n, seed)
	case "algo_knapsack":
		return algoKnapsack(n, seed)
	case "algo_lcs":
		return algoLcs(n, seed)
	case "crypto_lcg":
		return cryptoLcg(n, seed)
	case "io_file":
		return ioFile(n, seed)
	case "thread_parallel":
		return threadParallel(n, seed)
	case "json_ops":
		return jsonOps(n, seed)
	default:
		fmt.Fprintf(os.Stderr, "unknown op: %s\n", op)
		os.Exit(2)
	}
	return 0
}

func main() {
	scanner := bufio.NewScanner(os.Stdin)
	out := bufio.NewWriter(os.Stdout)
	for scanner.Scan() {
		fields := strings.Fields(scanner.Text())
		if len(fields) != 3 {
			continue
		}
		op := fields[0]
		n, errN := strconv.ParseInt(fields[1], 10, 64)
		seed, errS := strconv.ParseInt(fields[2], 10, 64)
		if errN != nil || errS != nil {
			fmt.Fprintln(os.Stderr, "invalid numeric request")
			os.Exit(2)
		}
		warm := runOp(op, n, seed)
		start := time.Now()
		checksum := runOp(op, n, seed)
		elapsed := time.Since(start).Nanoseconds()
		if elapsed <= 0 {
			elapsed = 1
		}
		if warm != checksum {
			fmt.Fprintf(os.Stderr, "warmup mismatch for %s\n", op)
			os.Exit(1)
		}
		if checksum < 0 || checksum >= mod {
			fmt.Fprintf(os.Stderr, "checksum out of range for %s\n", op)
			os.Exit(1)
		}
		fmt.Fprintf(out, "%s %d %d %d %d\n", op, n, seed, checksum, elapsed)
		out.Flush()
	}
}
