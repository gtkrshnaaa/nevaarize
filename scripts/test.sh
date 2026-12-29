#!/usr/bin/env bash
# ==============================================================================
# Nevaarize Isolated Test Runner
# Executes test suites, fuzzers, and benchmarks inside a resource-constrained
# Docker container enforcing 50% of currently free host CPU and RAM.
# ==============================================================================

set -euo pipefail

IMAGE_NAME="nevaarize-test:latest"
WORKSPACE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# ------------------------------------------------------------------------------
# Live Free Resource Discovery & 50% Ceiling Calculation
# ------------------------------------------------------------------------------
RESOURCE_PERCENT="${CONTAINER_RESOURCE_PERCENT:-50}"
MIN_CPU_BUDGET="${CONTAINER_MIN_CPU_BUDGET:-0.5}"
MIN_MEM_BUDGET_MB="${CONTAINER_MIN_MEM_BUDGET_MB:-768}"

resource_cpu_sample() {
    awk '/^cpu / {
        limit = NF < 9 ? NF : 9;
        idle = $5 + $6;
        total = 0;
        for (i = 2; i <= limit; i++) total += $i;
        print idle, total;
        exit;
    }' /proc/stat
}

read -r idle_a total_a < <(resource_cpu_sample)
sleep 0.25
read -r idle_b total_b < <(resource_cpu_sample)

TOTAL_CORES="$(nproc)"
FREE_CORES="$(awk -v t="$TOTAL_CORES" -v i="$((idle_b - idle_a))" -v a="$((total_b - total_a))" 'BEGIN {
    f = a > 0 ? t * (i / a) : t;
    if (f < 0) f = 0;
    if (f > t) f = t;
    printf "%.2f", f;
}')"
CONTAINER_CPUS="$(awk -v f="$FREE_CORES" -v p="$RESOURCE_PERCENT" 'BEGIN { printf "%.2f", f * (p / 100) }')"
AVAILABLE_MB="$(awk '/^MemAvailable:/ {print int($2 / 1024); exit}' /proc/meminfo)"
CONTAINER_MEM_MB=$((AVAILABLE_MB * RESOURCE_PERCENT / 100))

if awk -v v="$CONTAINER_CPUS" -v m="$MIN_CPU_BUDGET" 'BEGIN { exit !(v < m) }'; then
    echo "[x] Insufficient free CPU headroom: ${FREE_CORES} free, ${CONTAINER_CPUS} budget, minimum ${MIN_CPU_BUDGET}." >&2
    exit 1
fi
if [ "$CONTAINER_MEM_MB" -lt "$MIN_MEM_BUDGET_MB" ]; then
    echo "[x] Insufficient free RAM headroom: ${AVAILABLE_MB} MB free, ${CONTAINER_MEM_MB} MB budget, minimum ${MIN_MEM_BUDGET_MB} MB." >&2
    exit 1
fi

BUILD_JOBS="${BUILD_JOBS:-$(awk -v c="$CONTAINER_CPUS" 'BEGIN { j = int(c + 0.999); if (j < 1) j = 1; if (j > 2) j = 2; print j }')}"
export CONTAINER_CPUS CONTAINER_MEM_MB BUILD_JOBS

echo "================================================================================"
echo "[*] Nevaarize Isolated Container Sandbox"
echo "--------------------------------------------------------------------------------"
echo "[*] Host Free CPU    : ${FREE_CORES}/${TOTAL_CORES} cores -> Budget (${RESOURCE_PERCENT}%): ${CONTAINER_CPUS} cores"
echo "[*] Host Free RAM    : ${AVAILABLE_MB} MB -> Budget (${RESOURCE_PERCENT}%): ${CONTAINER_MEM_MB} MB"
echo "[*] Swap Thrash Guard: Enforced (Swap Limit = Memory Limit)"
echo "================================================================================"

# ------------------------------------------------------------------------------
# Pre-flight Image Check & Offline-Safe Fallback
# ------------------------------------------------------------------------------
RESOLVED_IMAGE="${IMAGE_NAME}"

ensure_image() {
    if [ -n "${NEVAARIZE_TEST_IMAGE:-}" ]; then
        RESOLVED_IMAGE="${NEVAARIZE_TEST_IMAGE}"
        return 0
    fi

    if docker image inspect "${IMAGE_NAME}" >/dev/null 2>&1; then
        RESOLVED_IMAGE="${IMAGE_NAME}"
        return 0
    fi

    if docker image inspect "aicodeeditor-builder:latest" >/dev/null 2>&1; then
        if ! timeout 2 bash -c 'cat < /dev/null > /dev/tcp/archive.ubuntu.com/80' >/dev/null 2>&1; then
            RESOLVED_IMAGE="aicodeeditor-builder:latest"
            echo "[!] Network offline; using cached sandbox image ${RESOLVED_IMAGE}."
            return 0
        fi
    fi

    echo "[*] Building Docker image ${IMAGE_NAME}..."
    if docker build -t "${IMAGE_NAME}" -f "${WORKSPACE_DIR}/Dockerfile" "${WORKSPACE_DIR}"; then
        RESOLVED_IMAGE="${IMAGE_NAME}"
        echo "[OK] Image build completed."
        return 0
    fi

    if docker image inspect "aicodeeditor-builder:latest" >/dev/null 2>&1; then
        RESOLVED_IMAGE="aicodeeditor-builder:latest"
        echo "[!] Docker apt build unavailable; falling back to cached ${RESOLVED_IMAGE}."
        return 0
    fi

    echo "[x] No suitable Docker sandbox image available." >&2
    exit 1
}

# ------------------------------------------------------------------------------
# Execution Helper
# ------------------------------------------------------------------------------
run_sandbox() {
    ensure_image
    local tty_arg=""
    if [ -t 0 ] && [ -t 1 ]; then
        tty_arg="-it"
    else
        tty_arg="-i"
    fi

    local extra_docker_args=()
    if [ "${SANDBOX_SECCOMP_UNCONFINED:-0}" = "1" ]; then
        extra_docker_args+=(--security-opt seccomp=unconfined)
    fi
    if [ "${SANDBOX_PRIVILEGED_NAMESPACES:-0}" = "1" ]; then
        extra_docker_args+=(--cap-add SYS_ADMIN --security-opt apparmor=unconfined --security-opt seccomp=unconfined)
    fi

    set +e
    docker run --rm ${tty_arg} \
        --network=none \
        --memory="${CONTAINER_MEM_MB}m" \
        --memory-swap="${CONTAINER_MEM_MB}m" \
        --cpus="${CONTAINER_CPUS}" \
        ${extra_docker_args[@]+"${extra_docker_args[@]}"} \
        -e HOME=/tmp \
        -e TMPDIR=/workspace/build/tmp \
        -e BUILD_JOBS="${BUILD_JOBS}" \
        -v "${WORKSPACE_DIR}:/workspace" \
        -w /workspace \
        "${RESOLVED_IMAGE}" \
        "$@"
    local exit_code=$?
    set -e

    if [ $exit_code -eq 137 ]; then
        echo "--------------------------------------------------------------------------------"
        echo "[!] Container terminated with exit code 137 (OOMKilled)."
        echo "[!] Memory exceeded the ${RESOURCE_PERCENT}% free host threshold (${CONTAINER_MEM_MB} MB)."
        echo "[!] Host system remains fully protected and responsive."
        echo "--------------------------------------------------------------------------------"
        return 137
    elif [ $exit_code -ne 0 ]; then
        echo "[x] Command failed with exit code ${exit_code}."
        return $exit_code
    fi
    return 0
}

# ------------------------------------------------------------------------------
# Subcommand Dispatch
# ------------------------------------------------------------------------------
MODE="${1:-all}"

case "$MODE" in
    rebuild-image)
        echo "[*] Rebuilding Docker image ${IMAGE_NAME}..."
        docker build --no-cache -t "${IMAGE_NAME}" -f "${WORKSPACE_DIR}/Dockerfile" "${WORKSPACE_DIR}"
        echo "[OK] Image rebuild completed."
        ;;

    all)
        echo "[*] Running dependency guard, clean build, smoke check, and core golden/negative tests..."
        run_sandbox bash -c "mkdir -p build/tmp && python3 scripts/check_dependencies.py --source-only && python3 tests/policy/test_dependency_guard.py && make -j\${BUILD_JOBS} release && python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only && ./bin/nevaarize examples/basics.nva && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --suite golden --suite negative --suite torture && ./bin/nevaarize tests/docs/runDocsTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/docs/runLanguageHygiene.nva && ./bin/nevaarize tests/goals/auditGoals.nva && python3 benchmarks/catalog/audit_catalog.py && python3 tests/benchmarks/run_benchmark_matrix_tests.py && ./bin/nevaarize tests/installer/runInstallTests.nva --installer scripts/install.sh && ./bin/nevaarize tests/validator/runValidatorTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/diagnostics/runDiagnosticsTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/tooling/runFormatterTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/tooling/runRegexTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/tooling/runDebugToolingTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/orchestrator/runOrchestratorTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/sandbox/runSandboxTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/stdlib/runStdlibExpansionTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/stdlib/runJsonPropertyTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/resources/runResourceBudgetTests.nva --bin ./bin/nevaarize && python3 tests/performance/run_benchmark_tests.py --bin ./bin/nevaarize && ./bin/nevaarize tests/packaging/runPackageTests.nva && ./bin/nevaarize tests/backend/runBackendTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/backend/runHttpExtensionsTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/lsp/runLspTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/lsp/runLspExtendedTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/product/runJobApiTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/backlog/runBacklogAudit.nva --bin ./bin/nevaarize"
        echo "[OK] Default verification finished successfully."
        ;;

    build)
        echo "[*] Enforcing dependency policy and compiling release binary in sandbox..."
        run_sandbox bash -c "mkdir -p build/tmp && python3 scripts/check_dependencies.py --source-only && make -j\${BUILD_JOBS} release && python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only"
        echo "[OK] Build completed."
        ;;

    clean-build)
        echo "[*] Enforcing dependency policy, cleaning and compiling baseline release binary in sandbox..."
        run_sandbox bash -c "python3 scripts/check_dependencies.py --source-only && make clean && mkdir -p build/tmp && make -j\${BUILD_JOBS} release && python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only"
        echo "[OK] Clean baseline build completed."
        ;;

    deps-check)
        echo "[*] Enforcing strict C++ stdlib-only dependency policy..."
        run_sandbox bash -c "mkdir -p build/tmp && python3 scripts/check_dependencies.py --source-only && python3 tests/policy/test_dependency_guard.py && make -j\${BUILD_JOBS} release && python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only"
        echo "[OK] Strict dependency policy guard passed."
        ;;

    build-tsan)
        echo "[*] Compiling ThreadSanitizer binary in sandbox..."
        run_sandbox bash -c "rm -rf build/tsan bin/nevaarize-tsan && mkdir -p build/tmp && make -j\${BUILD_JOBS} tsan"
        echo "[OK] TSan build completed (bin/nevaarize-tsan)."
        ;;

    tsan)
        if [ -z "${2:-}" ]; then
            echo "[x] Error: specify script path. Usage: ./scripts/test.sh tsan <path/to/script.nva>"
            exit 1
        fi
        run_sandbox bash -c "make -j\${BUILD_JOBS} tsan"
        echo "[*] Running script with ThreadSanitizer: $2"
        SANDBOX_SECCOMP_UNCONFINED=1 run_sandbox bash -c '
            if setarch "$(uname -m)" -R true 2>/dev/null; then
                exec setarch "$(uname -m)" -R ./bin/nevaarize-tsan "$@"
            fi
            tmp="$(mktemp)"
            attempt=1
            while [ "$attempt" -le 64 ]; do
                set +e
                ./bin/nevaarize-tsan "$@" 2>"$tmp"
                rc=$?
                set -e
                if [ "$rc" -eq 66 ] && grep -q "ThreadSanitizer: unexpected memory mapping" "$tmp"; then
                    attempt=$((attempt + 1))
                    continue
                fi
                cat "$tmp" >&2
                rm -f "$tmp"
                exit "$rc"
            done
            cat "$tmp" >&2
            rm -f "$tmp"
            echo "[x] ThreadSanitizer runtime failed to map shadow memory after retries" >&2
            exit 66
        ' -- "${@:2}"
        ;;

    tsan-suite)
        echo "[*] Compiling and running ThreadSanitizer concurrency gate..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} tsan"
        SANDBOX_SECCOMP_UNCONFINED=1 run_sandbox bash -c "./bin/nevaarize tests/concurrency/runTsan.nva --bin ./bin/nevaarize-tsan"
        echo "[OK] ThreadSanitizer concurrency gate passed."
        ;;

    build-asan)
        echo "[*] Compiling AddressSanitizer/LeakSanitizer binary in sandbox..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} asan"
        echo "[OK] ASan build completed (bin/nevaarize-asan)."
        ;;

    build-ubsan)
        echo "[*] Compiling UndefinedBehaviorSanitizer binary in sandbox..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} ubsan"
        echo "[OK] UBSan build completed (bin/nevaarize-ubsan)."
        ;;

    build-stress-gc)
        echo "[*] Compiling STRESS_GC binary in sandbox..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} stress-gc"
        echo "[OK] STRESS_GC build completed (bin/nevaarize-stress-gc)."
        ;;

    build-fuzz)
        echo "[*] Compiling libFuzzer targets in sandbox..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} fuzz"
        echo "[OK] Fuzz targets built (bin/nevaarize-fuzz-frontend, bin/nevaarize-fuzz-jit, bin/nevaarize-fuzz-json, bin/nevaarize-fuzz-protocols)."
        ;;

    run)
        if [ -z "${2:-}" ]; then
            echo "[x] Error: specify script path. Usage: ./scripts/test.sh run <path/to/script.nva>"
            exit 1
        fi
        run_sandbox bash -c "test -f bin/nevaarize || make -j\${BUILD_JOBS} release"
        echo "[*] Executing: nevaarize ${*:2}"
        run_sandbox ./bin/nevaarize "${@:2}"
        ;;

    asan)
        if [ -z "${2:-}" ]; then
            echo "[x] Error: specify script path. Usage: ./scripts/test.sh asan <path/to/script.nva>"
            exit 1
        fi
        run_sandbox bash -c "test -f bin/nevaarize-asan || make -j\${BUILD_JOBS} asan"
        echo "[*] Running script with AddressSanitizer & LeakSanitizer: $2"
        run_sandbox ./bin/nevaarize-asan "$2"
        ;;

    stress-gc)
        if [ -z "${2:-}" ]; then
            echo "[x] Error: specify script path. Usage: ./scripts/test.sh stress-gc <path/to/script.nva>"
            exit 1
        fi
        run_sandbox bash -c "test -f bin/nevaarize-stress-gc || make -j\${BUILD_JOBS} stress-gc"
        echo "[*] Running script under STRESS_GC: $2"
        run_sandbox ./bin/nevaarize-stress-gc "$2"
        ;;

    valgrind)
        if [ -z "${2:-}" ]; then
            echo "[x] Error: specify script path. Usage: ./scripts/test.sh valgrind <path/to/script.nva>"
            exit 1
        fi
        echo "[*] Ensuring debug binary is built for Valgrind..."
        run_sandbox bash -c "test -f bin/nevaarize-debug || make -j\${BUILD_JOBS} debug"
        echo "[*] Running Valgrind leak check on: $2"
        run_sandbox valgrind \
            --leak-check=full \
            --show-leak-kinds=all \
            --track-origins=yes \
            --error-exitcode=1 \
            ./bin/nevaarize-debug "$2"
        ;;

    golden)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --suite golden"
        ;;

    negative)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --suite negative"
        ;;

    torture)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --suite torture"
        ;;

    stress-gc-suite)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} stress-gc && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-stress-gc --suite golden --suite negative --suite torture"
        ;;

    asan-suite)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} asan && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-asan --suite golden --suite negative --suite torture"
        ;;

    ubsan-suite)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} ubsan && NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-ubsan --suite golden --suite negative --suite torture"
        ;;

    validator)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/validator/runValidatorTests.nva --bin ./bin/nevaarize"
        echo "[OK] Syntax validator regression suite passed."
        ;;

    diagnostics)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/diagnostics/runDiagnosticsTests.nva --bin ./bin/nevaarize"
        echo "[OK] Runtime diagnostics regression suite passed."
        ;;

    formatter)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/tooling/runFormatterTests.nva --bin ./bin/nevaarize"
        echo "[OK] Formatter regression suite passed."
        ;;

    regex)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/tooling/runRegexTests.nva --bin ./bin/nevaarize"
        echo "[OK] Bounded regex suite passed."
        ;;

    debug-tooling)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/tooling/runDebugToolingTests.nva --bin ./bin/nevaarize && python3 tests/tooling/run_debug_production_tests.py --bin ./bin/nevaarize"
        echo "[OK] Debug tooling suite passed."
        ;;

    platform)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/platform/runCryptoTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/platform/runTlsTests.nva --bin ./bin/nevaarize && python3 tests/platform/run_transport_tests.py --bin ./bin/nevaarize && ./bin/nevaarize tests/platform/runStoreTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/platform/runObservabilityTests.nva --bin ./bin/nevaarize"
        SANDBOX_PRIVILEGED_NAMESPACES=1 run_sandbox bash -c "./bin/nevaarize tests/platform/runSandboxLinuxTests.nva --bin ./bin/nevaarize"
        echo "[OK] Platform transport, storage, and sandbox tests passed."
        ;;

    orchestrator)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/orchestrator/runOrchestratorTests.nva --bin ./bin/nevaarize"
        echo "[OK] Orchestrator stdlib verification passed."
        ;;

    docs)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/docs/runDocsTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/docs/runLanguageHygiene.nva"
        echo "[OK] Terminal documentation verification passed."
        ;;

    hygiene)
        run_sandbox bash -c "./bin/nevaarize tests/docs/runLanguageHygiene.nva"
        echo "[OK] English-only language hygiene verification passed."
        ;;

    goals)
        run_sandbox bash -c "./bin/nevaarize tests/goals/auditGoals.nva"
        echo "[OK] Persistent goals audit passed."
        ;;

    typed)
        run_sandbox bash -c "./bin/nevaarize tests/typed/runTypedTests.nva && ./bin/nevaarize tests/typed/runG006Tests.nva && ./bin/nevaarize tests/typed/runTypedTorture.nva && python3 tests/typed/run_typed_benchmark.py"
        echo "[OK] G005/G006 optional static typed mode verification passed."
        ;;

    benchmarks-audit)
        run_sandbox bash -c "python3 benchmarks/catalog/audit_catalog.py && python3 tests/benchmarks/run_benchmark_matrix_tests.py"
        echo "[OK] Benchmark catalog audit passed."
        ;;

    benchmarks)
        run_sandbox bash -c "python3 benchmarks/catalog/audit_catalog.py && python3 tests/benchmarks/run_benchmark_matrix_tests.py && python3 benchmarks/runners/run_matrix.py --rounds ${BENCH_ROUNDS:-101} && python3 benchmarks/runners/gate_matrix.py --current benchmarks/results/latest/results.json --baseline benchmarks/results/g002-final/results.json --min-rounds ${BENCH_ROUNDS:-101} --report benchmarks/results/latest/gate.json && python3 tests/benchmarks/run_randomized_conformance.py"
        echo "[OK] Cross-language benchmark matrix passed."
        ;;

    installer)
        run_sandbox bash -c "mkdir -p build/tmp && ./bin/nevaarize tests/installer/runInstallTests.nva --installer scripts/install.sh"
        echo "[OK] Installer verification passed."
        ;;

    backlog)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/backlog/runBacklogAudit.nva --bin ./bin/nevaarize"
        echo "[OK] Algorithm backlog audit passed."
        ;;

    sandbox)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/sandbox/runSandboxTests.nva --bin ./bin/nevaarize"
        echo "[OK] Capability and process sandbox verification passed."
        ;;

    product)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/product/runJobApiTests.nva --bin ./bin/nevaarize"
        echo "[OK] Durable job API product verification passed."
        ;;

    stdlib)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/stdlib/runStdlibExpansionTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/stdlib/runJsonPropertyTests.nva --bin ./bin/nevaarize"
        echo "[OK] Production stdlib expansion verification passed."
        ;;

    resources)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/resources/runResourceBudgetTests.nva --bin ./bin/nevaarize"
        echo "[OK] Dynamic resource budget verification passed."
        ;;

    performance)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && python3 tests/performance/run_benchmark_tests.py --bin ./bin/nevaarize"
        echo "[OK] Benchmark contract verification passed."
        ;;

    packaging)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/packaging/runPackageTests.nva"
        echo "[OK] Deterministic release packaging verification passed."
        ;;

    lsp)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/lsp/runLspTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/lsp/runLspExtendedTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/lsp/runLspProductionTests.nva --bin ./bin/nevaarize"
        echo "[OK] Language Server Protocol verification passed."
        ;;

    invariants)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} invariants && ./bin/nevaarize tests/invariants/auditSourceSize.nva && ./bin/nevaarize tests/invariants/auditGcBridges.nva && ./bin/nevaarize tests/invariants/auditBridgeErrorPaths.nva && ./bin/nevaarize tests/invariants/auditRuntimeHandles.nva && ./bin/nevaarize tests/invariants/checkSoundnessModel.nva"
        echo "[OK] Mechanical source size, GC, codegen, bridge, runtime handle, and soundness model invariants passed."
        ;;

    resolver)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && python3 tests/adversarial/run_resolver.py --bin ./bin/nevaarize"
        echo "[OK] Dependency-free resolver tests passed."
        ;;

    failure-injection)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release stress-gc asan && ./bin/nevaarize tests/adversarial/runFailureInjection.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc && ./bin/nevaarize tests/adversarial/runFailureInjection.nva --bin ./bin/nevaarize-asan"
        echo "[OK] Low-memory failure injection tests passed."
        ;;

    stability)
        echo "[*] Running engine stability proof clusters..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release stress-gc asan ubsan && ASAN_OPTIONS=quarantine_size_mb=16:detect_leaks=1 ./bin/nevaarize tests/stability/runStability.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc --asan-bin ./bin/nevaarize-asan --ubsan-bin ./bin/nevaarize-ubsan"
        echo "[OK] Engine stability proof passed."
        ;;

    backend)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/backend/runBackendTests.nva --bin ./bin/nevaarize && ./bin/nevaarize tests/backend/runHttpExtensionsTests.nva --bin ./bin/nevaarize"
        echo "[OK] Backend hardening and operations gate passed."
        ;;

    http-extensions)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/backend/runHttpExtensionsTests.nva --bin ./bin/nevaarize"
        echo "[OK] HTTP extension gate passed."
        ;;

    adversarial)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release stress-gc && NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize tests/adversarial/runAdversarial.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc --verify-jit"
        echo "[OK] Adversarial boundary matrix passed."
        ;;

    examples-stress)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} stress-gc && NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize tests/adversarial/runExamplesStressGc.nva --bin ./bin/nevaarize-stress-gc --jobs 4 --timeout 60"
        echo "[OK] Full example corpus passed under stress-GC."
        ;;

    examples-valgrind)
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release-dynamic && ./bin/nevaarize tests/adversarial/runExamplesStressGc.nva --bin ./bin/nevaarize-dynamic --valgrind --jobs 4 --timeout 300 --exclude examples/concurrentStress.nva"
        echo "[OK] Full example corpus (minus concurrency stress harness) passed under Valgrind."
        ;;

    contract)
        run_sandbox bash -c "
            set -euo pipefail
            mkdir -p build/tmp
            make -j\${BUILD_JOBS} release stress-gc invariants
            for f in tests/golden/01_*.nva tests/golden/02_*.nva tests/golden/03_*.nva tests/golden/04_*.nva tests/golden/06_*.nva tests/golden/09_*.nva; do
                ./bin/nevaarize --verify-jit \"\$f\"
            done
            NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize tests/adversarial/runAdversarial.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc --verify-jit
        "
        echo "[OK] Runtime contract parity and boundary verification passed."
        ;;

    diff)
        COUNT="${2:-500}"
        SEED="${3:-1337}"
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/differential/diffRunner.nva --check-no-opt --check-eval-oracle --check-ir-opt --count ${COUNT} --seed ${SEED}"
        ;;

    fuzz)
        SECONDS_PER_TARGET="${2:-15}"
        run_sandbox bash -c "mkdir -p build/tmp tests/fuzz/corpus_frontend tests/fuzz/corpus_jit tests/fuzz/corpus_json tests/fuzz/corpus_protocols && make -j\${BUILD_JOBS} fuzz && ./bin/nevaarize-fuzz-frontend tests/fuzz/corpus_frontend -max_total_time=${SECONDS_PER_TARGET} -max_len=4096 && ./bin/nevaarize-fuzz-jit tests/fuzz/corpus_jit -max_total_time=${SECONDS_PER_TARGET} -max_len=4096 && ./bin/nevaarize-fuzz-json tests/fuzz/corpus_json -max_total_time=${SECONDS_PER_TARGET} -max_len=65536 && ./bin/nevaarize-fuzz-protocols tests/fuzz/corpus_protocols -max_total_time=${SECONDS_PER_TARGET} -max_len=8192"
        ;;

    quarantine)
        echo "[*] Ensuring release binary is compiled..."
        run_sandbox bash -c "test -f bin/nevaarize || make -j\${BUILD_JOBS} release"
        echo "[*] Executing quarantine test suite across examples/richcodesample/*.nva..."
        run_sandbox bash -c '
            passed=0
            failed=0
            total=0
            for f in examples/richcodesample/*.nva; do
                total=$((total + 1))
                fname=$(basename "$f")
                if ./bin/nevaarize "$f" >/dev/null 2>&1; then
                    passed=$((passed + 1))
                    echo "[PASS] $fname"
                else
                    failed=$((failed + 1))
                    echo "[FAIL] $fname"
                fi
            done
            echo "--------------------------------------------------------------------------------"
            echo "Quarantine results: $passed/$total passed ($failed failed)."
            if [ "$failed" -gt 0 ]; then
                exit 1
            fi
        '
        ;;

    examples)
        echo "[*] Ensuring release binary is compiled..."
        run_sandbox bash -c "test -f bin/nevaarize || make -j\${BUILD_JOBS} release"
        echo "[*] Executing comprehensive example suite and regenerating verification report..."
        run_sandbox bash examples/runExamples.sh
        echo "[OK] Example suite verification completed."
        ;;

    harness)
        echo "[*] Running headless JSON harness and stdlib verification suite..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && ./bin/nevaarize tests/harness/runTests.nva"
        echo "[OK] Harness verification finished successfully."
        ;;

    adequacy)
        echo "[*] Running dependency guard and computational adequacy verification suite..."
        run_sandbox bash -c "mkdir -p build/tmp && python3 scripts/check_dependencies.py --source-only && python3 tests/policy/test_dependency_guard.py && make -j\${BUILD_JOBS} release && python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only && ./bin/nevaarize tests/adequacy/runAdequacy.nva"
        ;;

    harness-bench)
        echo "[*] Running headless JSON harness and stdlib benchmarks..."
        run_sandbox bash -c "mkdir -p build/tmp && make -j\${BUILD_JOBS} release && python3 tests/harness/run_benchmarks.py"
        echo "[OK] Harness benchmarks finished."
        ;;

    verify)
        echo "[*] Running complete multi-layer Nevaarize verification pipeline..."
        run_sandbox bash -c "
            set -euo pipefail
            mkdir -p build/tmp tests/fuzz/corpus_frontend tests/fuzz/corpus_jit tests/fuzz/corpus_json tests/fuzz/corpus_protocols
            python3 scripts/check_dependencies.py --source-only
            python3 tests/policy/test_dependency_guard.py
            for target in release debug stress-gc asan ubsan tsan fuzz invariants; do
                make -j\${BUILD_JOBS} \"\$target\"
            done
            python3 scripts/check_dependencies.py --binary ./bin/nevaarize --binary-only
            NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize --suite golden --suite negative --suite torture
            NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-stress-gc --suite golden --suite negative --suite torture
            NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-asan --suite golden --suite negative --suite torture
            NEVAARIZE_WORKER_MEMORY_BYTES=4294967296 ./bin/nevaarize tests/runner.nva --bin ./bin/nevaarize-ubsan --suite golden --suite negative --suite torture
            ./bin/nevaarize tests/docs/runDocsTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/docs/runLanguageHygiene.nva
            ./bin/nevaarize tests/goals/auditGoals.nva
            ./bin/nevaarize tests/typed/runTypedTests.nva
            ./bin/nevaarize tests/typed/runG006Tests.nva
            ./bin/nevaarize tests/typed/runTypedTorture.nva
            python3 tests/typed/run_typed_benchmark.py
            python3 benchmarks/catalog/audit_catalog.py
            python3 tests/benchmarks/run_benchmark_matrix_tests.py
            python3 tests/benchmarks/run_randomized_conformance.py --build
            ./bin/nevaarize tests/installer/runInstallTests.nva --installer scripts/install.sh
            ./bin/nevaarize tests/backlog/runBacklogAudit.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/validator/runValidatorTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/diagnostics/runDiagnosticsTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/tooling/runFormatterTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/tooling/runRegexTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/tooling/runDebugToolingTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/orchestrator/runOrchestratorTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/sandbox/runSandboxTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/stdlib/runStdlibExpansionTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/stdlib/runJsonPropertyTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/resources/runResourceBudgetTests.nva --bin ./bin/nevaarize
            python3 tests/performance/run_benchmark_tests.py --bin ./bin/nevaarize
            ./bin/nevaarize tests/packaging/runPackageTests.nva
            ./bin/nevaarize tests/platform/runCryptoTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/platform/runTlsTests.nva --bin ./bin/nevaarize
            python3 tests/platform/run_transport_tests.py --bin ./bin/nevaarize
            ./bin/nevaarize tests/platform/runStoreTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/platform/runObservabilityTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/lsp/runLspTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/lsp/runLspExtendedTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/lsp/runLspProductionTests.nva --bin ./bin/nevaarize
            python3 tests/tooling/run_debug_production_tests.py --bin ./bin/nevaarize
            ./bin/nevaarize tests/product/runJobApiTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/adequacy/runAdequacy.nva
            ./bin/nevaarize tests/invariants/auditSourceSize.nva
            ./bin/nevaarize tests/invariants/auditGcBridges.nva
            ./bin/nevaarize tests/invariants/auditBridgeErrorPaths.nva
            ./bin/nevaarize tests/invariants/auditRuntimeHandles.nva
            ./bin/nevaarize tests/invariants/checkSoundnessModel.nva
            for f in tests/golden/01_*.nva tests/golden/02_*.nva tests/golden/03_*.nva tests/golden/04_*.nva tests/golden/06_*.nva tests/golden/09_*.nva; do
                ./bin/nevaarize --verify-jit \"\$f\"
            done
            NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize tests/adversarial/runAdversarial.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc --verify-jit
            python3 tests/adversarial/run_resolver.py --bin ./bin/nevaarize
            ./bin/nevaarize tests/adversarial/runFailureInjection.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc
            ./bin/nevaarize tests/adversarial/runFailureInjection.nva --bin ./bin/nevaarize-asan
            ASAN_OPTIONS=quarantine_size_mb=16:detect_leaks=1 ./bin/nevaarize tests/stability/runStability.nva --bin ./bin/nevaarize --stress-bin ./bin/nevaarize-stress-gc --asan-bin ./bin/nevaarize-asan --ubsan-bin ./bin/nevaarize-ubsan
            ./bin/nevaarize tests/backend/runBackendTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/backend/runHttpExtensionsTests.nva --bin ./bin/nevaarize
            ./bin/nevaarize tests/differential/diffRunner.nva --check-no-opt --check-eval-oracle --check-ir-opt --count 10000 --seed 2026
            ./bin/nevaarize-fuzz-frontend tests/fuzz/corpus_frontend -max_total_time=30 -max_len=4096 -seed=2026
            ./bin/nevaarize-fuzz-jit tests/fuzz/corpus_jit -max_total_time=30 -max_len=4096 -seed=2026
            ./bin/nevaarize-fuzz-json tests/fuzz/corpus_json -max_total_time=30 -max_len=65536 -seed=2026
            ./bin/nevaarize-fuzz-protocols tests/fuzz/corpus_protocols -max_total_time=30 -max_len=8192 -seed=2026
            if command -v valgrind >/dev/null 2>&1; then
                valgrind --leak-check=full --error-exitcode=1 ./bin/nevaarize-debug tests/torture/memory_gc_torture.nva
            else
                echo '[!] valgrind not installed in fallback image; ASan+LSan+UBSan checks already executed.'
            fi
            NEVAARIZE_GC_VERIFY=1 ./bin/nevaarize tests/adversarial/runExamplesStressGc.nva --bin ./bin/nevaarize-stress-gc --jobs 4 --timeout 60
            ASAN_OPTIONS=quarantine_size_mb=16:detect_leaks=1 ./bin/nevaarize tests/adversarial/runExamplesStressGc.nva --bin ./bin/nevaarize-asan --jobs 1 --timeout 90
            ./bin/nevaarize tests/adversarial/runExamplesStressGc.nva --bin ./bin/nevaarize-ubsan --jobs 2 --timeout 90
            bash examples/runExamples.sh
        "
        echo "[*] Running Linux namespace, seccomp, rootfs, and cgroup sandbox gate..."
        SANDBOX_PRIVILEGED_NAMESPACES=1 run_sandbox bash -c "./bin/nevaarize tests/platform/runSandboxLinuxTests.nva --bin ./bin/nevaarize"
        echo "[*] Running ThreadSanitizer concurrency gate..."
        SANDBOX_SECCOMP_UNCONFINED=1 run_sandbox bash -c "./bin/nevaarize tests/concurrency/runTsan.nva --bin ./bin/nevaarize-tsan"
        echo "[OK] Full verification pipeline passed."
        ;;

    shell)
        echo "[*] Launching interactive shell inside resource-constrained container..."
        run_sandbox bash
        ;;

    stats)
        echo "[*] Monitoring running Docker container resource stats..."
        docker stats
        ;;

    help|--help|-h)
        echo "Usage: ./scripts/test.sh [command] [args]"
        echo ""
        echo "Commands:"
        echo "  all                   Build release and run golden/negative/torture, docs, installer, validator, diagnostics, orchestrator, sandbox, stdlib, resources, performance, packaging, lsp, product, and backlog suites (default)"
        echo "  verify                Run full multi-layer suite (dependency policy, golden, negative, torture, docs, goals, installer, backlog, validator, diagnostics, http-extensions, orchestrator, sandbox, stdlib, resources, performance, packaging, lsp, product, adequacy, backend, stress-gc, asan, ubsan, tsan, diff, fuzz, valgrind, invariants, adversarial, stress examples)"
        echo "  deps-check            Enforce strict C++ stdlib-only dependency policy guard"
        echo "  adequacy              Run computational adequacy suite and print weighted 100/100 rate"
        echo "  clean-build           Rebuild release from a clean tree with portable baseline flags"
        echo "  build-tsan | tsan     Build and run the ThreadSanitizer binary"
        echo "  build                 Compile release binary inside container"
        echo "  build-asan            Compile binary with AddressSanitizer/LeakSanitizer"
        echo "  build-ubsan           Compile binary with UndefinedBehaviorSanitizer"
        echo "  build-stress-gc       Compile binary with NEVAARIZE_STRESS_GC enabled"
        echo "  build-fuzz            Compile libFuzzer targets with clang++"
        echo "  rebuild-image         Rebuild Docker image from Dockerfile"
        echo "  golden                Run positive golden assertion suite"
        echo "  negative              Run negative error-contract test suite"
        echo "  torture               Run combinatorial micro-semantics torture suite"
        echo "  stress-gc-suite       Run golden, negative & torture suites under STRESS_GC"
        echo "  asan-suite            Run golden, negative & torture suites under ASan/LSan"
        echo "  ubsan-suite           Run golden, negative & torture suites under UBSan"
        echo "  docs                  Run terminal documentation CLI, canonical module docs, and language hygiene checks"
        echo "  hygiene               Scan repository text for non-English prose, em dashes, and emoji-like code points"
        echo "  goals                 Audit persistent goals metadata, timelines, evidence, and INDEX parity"
        echo "  benchmarks-audit      Audit G001 catalog schema, coverage, applicability, and runner parser tests"
        echo "  benchmarks            Run controlled 101-round G001 matrix, regression gate, and publish results"
        echo "  installer             Run curl installer archive build, install, smoke, and docs checks"
        echo "  backlog               Run reconciled 245-case algorithm backlog audit"
        echo "  sandbox               Run monotonic capability and process sandbox contract checks"
        echo "  stdlib                Run sync/crypto/JSON production stdlib expansion and property checks"
        echo "  resources             Run cgroup/host realtime smart resource budget, override, and behavior checks"
        echo "  performance           Run strict-default and opt-in benchmark contract checks"
        echo "  packaging             Run deterministic release package, checksum, layout, and extraction checks"
        echo "  lsp                   Run Language Server Protocol diagnostics, hover, completion, and lifecycle checks"
        echo "  product               Run durable /v1/jobs product API end-to-end checks"
        echo "  validator             Run lexer, parser, and grammar validator regression fixtures"
        echo "  diagnostics           Run source-located bounded runtime diagnostics tests"
        echo "  http-extensions       Run HTTP streaming, Unix listener, routing, cookie, and multipart tests"
        echo "  orchestrator          Run Linux x86-64 orchestrator stdlib lifecycle and policy gates"
        echo "  invariants            Build and run mechanical GC, codegen, and bridge audit invariants"
        echo "  resolver              Run dependency-free numeric/hosts/DNS/HTTP localhost resolver tests"
        echo "  failure-injection     Run low-memory, dead-temp liveness, OOM, and mmap failure tests"
        echo "  stability             Run engine stability clusters across release, stress-GC, sanitizer, soak, and differential gates"
        echo "  tsan-suite            Build and run ThreadSanitizer async, sync, HTTP, and resolver concurrency gate"
        echo "  backend               Run HTTP hardening, lifecycle, logging, metrics, and limit gates"
        echo "  adversarial           Run boundary matrix across JIT, no-opt, evaluator & stress-GC"
        echo "  examples-stress       Run full example corpus under STRESS_GC"
        echo "  examples-valgrind     Run example corpus under Valgrind memcheck (excludes timed concurrency stress)"
        echo "  contract              Run --verify-jit parity, invariants & adversarial contract gates"
        echo "  diff [N] [seed]       Run N differential random programs against reference oracle"
        echo "  fuzz [seconds]        Run libFuzzer on frontend and JIT for N seconds each"
        echo "  quarantine            Run quarantine test suite across rich code samples"
        echo "  harness               Run headless JSON harness protocol and stdlib tests"
        echo "  harness-bench         Run headless JSON harness and stdlib benchmarks"
        echo "  examples              Run comprehensive example runner (examples/runExamples.sh)"
        echo "  run <script.nva>      Execute script inside container"
        echo "  asan <script.nva>     Execute script under AddressSanitizer & LeakSanitizer"
        echo "  stress-gc <script>    Execute script under STRESS_GC"
        echo "  valgrind <script>     Run Valgrind memcheck on script"
        echo "  shell                 Spawn interactive bash shell inside container"
        echo "  stats                 Stream live container CPU/RAM stats"
        echo "  help                  Display this help reference"
        ;;

    *)
        if [ -f "$MODE" ]; then
            if [[ "$MODE" == *.sh ]]; then
                echo "[*] Executing shell script in sandbox: $MODE"
                run_sandbox bash "$MODE" "${@:2}"
            else
                echo "[*] Executing script: $MODE"
                run_sandbox ./bin/nevaarize "$MODE"
            fi
        else
            echo "[x] Unknown command or file: $MODE"
            echo "Run './scripts/test.sh help' for usage."
            exit 1
        fi
        ;;
esac
