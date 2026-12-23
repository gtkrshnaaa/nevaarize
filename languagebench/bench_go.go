package main

import (
	"fmt"
	"os"
	"time"
)

type Obj struct {
	val float64
}

func printHeader() {
	fmt.Println("  -------------------------------------------------------------")
	fmt.Println("  Benchmark       |     Performance     | Time")
	fmt.Println("  -------------------------------------------------------------")
}

func printResult(name string, ops float64, sec float64) {
	fmt.Printf("  %-15s | %15.2f OPS/sec | %.4fs\n", name, ops, sec)
}

func benchInt() {
	limit := 1000000000
	start := time.Now()
	var acc int64 = 0
	for i := int64(0); i < int64(limit); i++ {
		acc += i & 65535
	}
	sec := time.Since(start).Seconds()
	if acc != 32767142566656 {
		fmt.Fprintf(os.Stderr, "  [FAIL] verify intAdd expected=32767142566656 actual=%d\n", acc)
		os.Exit(1)
	}
	fmt.Printf("  [PASS] verify intAdd = %d\n", acc)
	ops := float64(limit) / sec
	printResult("Integer Add", ops, sec)
}

func benchDouble() {
	limit := 100000000
	val := 0.0
	start := time.Now()
	for i := 0; i < limit; i++ {
		val += 1.1
	}
	sec := time.Since(start).Seconds()
	if !(val > 109999000.0 && val < 110001000.0) {
		fmt.Fprintf(os.Stderr, "  [FAIL] verify doubleArith actual=%.17g\n", val)
		os.Exit(1)
	}
	fmt.Println("  [PASS] verify doubleArith")
	ops := float64(limit) / sec
	printResult("Double Arith", ops, sec)
}

func benchString() {
	limit := 500000
	s := ""
	start := time.Now()
	i := 0
	for i < limit {
		s += "a"
		i++
	}
	sec := time.Since(start).Seconds()
	if len(s) != 500000 {
		fmt.Fprintf(os.Stderr, "  [FAIL] verify stringConcat len=%d\n", len(s))
		os.Exit(1)
	}
	fmt.Printf("  [PASS] verify stringConcat = %d\n", len(s))
	ops := float64(limit) / sec
	printResult("String Concat", ops, sec)
}

func benchArray() {
	limit := 1000000
	var arr []float64
	start := time.Now()
	i := 0
	for i < limit {
		arr = append(arr, float64(i))
		i++
	}
	sec := time.Since(start).Seconds()
	if len(arr) != 1000000 || arr[999999] != 999999.0 {
		fmt.Fprintf(os.Stderr, "  [FAIL] verify arrayPush len=%d\n", len(arr))
		os.Exit(1)
	}
	fmt.Printf("  [PASS] verify arrayPush = %d\n", len(arr))
	ops := float64(limit) / sec
	printResult("Array Push", ops, sec)
}

func benchStruct() {
	limit := 50000000
	o := Obj{val: 0}
	total := 0.0
	start := time.Now()
	for i := 0; i < limit; i++ {
		o.val = float64(i)
		total += o.val
	}
	sec := time.Since(start).Seconds()
	if total != 1249999975000000.0 || o.val != 49999999.0 {
		fmt.Fprintf(os.Stderr, "  [FAIL] verify structAccess total=%.17g field=%.17g\n", total, o.val)
		os.Exit(1)
	}
	fmt.Printf("  [PASS] verify structAccess = %.17g\n", total)
	ops := float64(limit) / sec
	printResult("Struct Access", ops, sec)
}

func main() {
	fmt.Println(">>> Go Benchmark Suite <<<")
	printHeader()
	benchInt()
	benchDouble()
	benchString()
	benchArray()
	benchStruct()
	fmt.Println("  -------------------------------------------------------------")
	fmt.Println("")
}
