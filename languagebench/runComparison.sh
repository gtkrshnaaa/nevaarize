#!/bin/bash
set -euo pipefail

# Determine script directory and project root
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

cleanup() {
    rm -f bench_cpp bench_c bench_rust bench_zig bench_zig.o bench_go BenchJava.class 'BenchJava$Obj.class'
}
trap cleanup EXIT

for tool in make clang++ gcc rustc zig go javac java node php lua5.4 luajit python3 taskset timeout; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Missing required benchmark tool: $tool" >&2
        exit 1
    fi
done

BENCH_CPU="${BENCH_CPU:-0}"
if [ -n "${NEVAARIZE_FLOAT_REASSOC:-}" ] && [ "${NEVAARIZE_FLOAT_REASSOC}" != "0" ]; then
    FLOAT_MODE="opt-in reassociation (NEVAARIZE_FLOAT_REASSOC=${NEVAARIZE_FLOAT_REASSOC})"
else
    unset NEVAARIZE_FLOAT_REASSOC
    FLOAT_MODE="strict sequential IEEE-754 (NEVAARIZE_FLOAT_REASSOC unset)"
fi

# Warm the pinned benchmark core before any language runs so turbo frequency
# and cache state are equivalent for the first measured process.
warm_bench_cpu() {
    timeout "$1" taskset -c "$BENCH_CPU" yes >/dev/null 2>&1 || true
}
warm_bench_cpu 3

# Build Nevaarize first
cd "$ROOT_DIR" && make -s -j"${BUILD_JOBS:-1}"
cd "$SCRIPT_DIR"

REPORT_FILE="${BENCH_REPORT_FILE:-battle_report.txt}"

# Detect System Specs
CPU_INFO=$(grep "model name" /proc/cpuinfo | head -n 1 | cut -d ':' -f 2 | xargs)
MEM_TOTAL=$(grep MemTotal /proc/meminfo | awk '{print $2/1024 " MB"}')
OS_INFO=$(cat /etc/os-release | grep PRETTY_NAME | cut -d '"' -f 2)

# Resource Monitor Wrapper function
function run_bench() {
    warm_bench_cpu 0.5
    /usr/bin/time -f "\n[System Resources]\n  Peak RAM : %M KB\n  CPU Load : %P\n  Total Time: %e s" taskset -c "$BENCH_CPU" "$@" 2>&1
}

{
echo "================================================================================"
echo "                   ULTIMATE LANGUAGE BENCHMARK BATTLE"
echo "================================================================================"
echo "Execution Date: $(date)"
echo ""
echo "SYSTEM SPECIFICATIONS:"
echo "  OS:  $OS_INFO"
echo "  CPU: $CPU_INFO"
echo "  RAM: $MEM_TOTAL"
echo "  CPU Affinity: CPU ${BENCH_CPU} (pinned and warmed before each run)"
echo "  Nevaarize Float Mode: ${FLOAT_MODE}"
echo "================================================================================"

# Helper for clearer separation
function print_sep() {
    echo ""
    echo "================================================================================"
}

print_sep
echo "--- Nevaarize ---"
echo "Arch: JIT Compiled (Linux x86-64 Native) - High Performance"
run_bench ../bin/nevaarize bench_nevaarize.nva

# C++
print_sep
echo "--- C++ (Clang -O3, C++26) ---"
echo "Arch: Native Machine Code (Compiled)"
clang++ -O3 -std=c++26 -o bench_cpp bench_cpp.cpp
run_bench ./bench_cpp
rm bench_cpp

# C
print_sep
echo "--- C (GCC -O3) ---"
echo "Arch: Native Machine Code (Compiled)"
gcc -O3 -o bench_c bench_c.c
run_bench ./bench_c
rm bench_c

# Rust
print_sep
echo "--- Rust ---"
echo "Arch: Native Machine Code (LLVM Optimized)"
if command -v rustc &> /dev/null; then
    rustc -O -o bench_rust bench_rust.rs
    run_bench ./bench_rust
    rm bench_rust
else
    echo "Rust not found."
fi

# Zig
print_sep
echo "--- Zig ---"
echo "Arch: Native Machine Code (LLVM Optimized)"
if command -v zig &> /dev/null; then
    zig build-exe bench_zig.zig -O ReleaseFast -fno-lto
    run_bench ./bench_zig
    rm bench_zig bench_zig.o 2>/dev/null
else
    echo "Zig not found."
fi

# Go
print_sep
echo "--- Go ---"
echo "Arch: Native Machine Code (Compiled + GC)"
go build -o bench_go bench_go.go
run_bench ./bench_go
rm -f bench_go

# Java
print_sep
echo "--- Java ---"
echo "Arch: JIT Compiled - HotSpot VM (Machine Code)"
javac BenchJava.java
run_bench java BenchJava
rm -f BenchJava.class 'BenchJava$Obj.class' 

# Node.js
print_sep
echo "--- Node.js ---"
echo "Arch: JIT Compiled - V8 Engine (Machine Code)"
run_bench node bench_node.js

# PHP (Standard)
print_sep
echo "--- PHP 8 (Standard) ---"
echo "Arch: Bytecode (Stack-based) - Zend (OpCache Only)"
run_bench php -d opcache.jit_buffer_size=0 bench_php.php

# PHP (JIT)
print_sep
echo "--- PHP 8 (JIT) ---"
echo "Arch: Zend Engine + JIT Enabled (Max Power)"
run_bench php -d opcache.enable_cli=1 -d opcache.jit=1255 -d opcache.jit_buffer_size=128M bench_php.php

# Lua (Standard)
print_sep
echo "--- Lua 5.4 ---"
echo "Arch: Bytecode (Register-based) - Standard Interpreter"
run_bench lua5.4 bench_lua.lua

# LuaJIT
print_sep
echo "--- LuaJIT (2.1-dev) ---"
echo "Arch: JIT Compiled - Trace-based Compiler"
run_bench luajit bench_lua.lua

# Python
print_sep
echo "--- Python 3 ---"
echo "Arch: Bytecode (Stack-based) - CPython Interpreter"
run_bench python3 bench_python.py

print_sep
echo "Benchmark Complete."

} | tee "$REPORT_FILE"

echo ""
echo "Detailed report saved to: $REPORT_FILE"
