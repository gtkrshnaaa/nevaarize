#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    double val;
} Obj;

void printResult(const char* name, double ops, double sec) {
    printf("  %-15s | %15.2f OPS/sec | %.4fs\n", name, ops, sec);
}

void printHeader() {
    printf("  -------------------------------------------------------------\n");
    printf("  Benchmark       |     Performance     | Time\n");
    printf("  -------------------------------------------------------------\n");
}

double get_time() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void benchInt() {
    long long limit = 1000000000;
    long long acc = 0;
    double start = get_time();

    for (long long i = 0; i < limit; ++i) {
        acc += (i & 65535LL);
    }

    double end = get_time();
    if (acc != 32767142566656LL) {
        fprintf(stderr, "  [FAIL] verify intAdd expected=32767142566656 actual=%lld\n", acc);
        exit(1);
    }
    printf("  [PASS] verify intAdd = %lld\n", acc);
    double sec = end - start;
    double ops = limit / sec;
    printResult("Integer Add", ops, sec);
}

void benchDouble() {
    long long limit = 100000000;
    double val = 0.0;
    double start = get_time();

    for (long long i = 0; i < limit; ++i) {
        val += 1.1;
    }

    double end = get_time();
    if (!(val > 109999000.0 && val < 110001000.0)) {
        fprintf(stderr, "  [FAIL] verify doubleArith actual=%.17g\n", val);
        exit(1);
    }
    printf("  [PASS] verify doubleArith\n");
    double sec = end - start;
    double ops = limit / sec;
    printResult("Double Arith", ops, sec);
}

void benchString() {
    long long limit = 500000;
    double start = get_time();
    
    // C strings (malloc/realloc simulation or simple strcat to big buffer?)
    // High-level languages utilize dynamic strings. We should simulate that somewhat.
    // Naive repeated strcat is O(N^2). This matches what "s += 'a'" does in truly immutable envs or simple dynamic arrays.
    
    char* s = (char*)malloc(1);
    s[0] = '\0';
    size_t len = 0;
    size_t cap = 1;
    
    long long i = 0;
    while (i < limit) {
        // Append 'a'
        if (len + 1 >= cap) {
            cap *= 2; // Basic growth strategy
            s = (char*)realloc(s, cap);
        }
        s[len] = 'a';
        s[len+1] = '\0';
        len++;
        i++;
    }
    
    double end = get_time();
    if (len != 500000 || s[len - 1] != 'a') {
        fprintf(stderr, "  [FAIL] verify stringConcat len=%zu\n", len);
        exit(1);
    }
    printf("  [PASS] verify stringConcat = %zu\n", len);
    double sec = end - start;
    double ops = limit / sec;
    printResult("String Concat", ops, sec);
    free(s);
}

void benchArray() {
    long long limit = 1000000;
    double start = get_time();
    
    // Dynamic array simulation
    double* arr = (double*)malloc(sizeof(double));
    size_t size = 0;
    size_t cap = 1;
    
    long long i = 0;
    while (i < limit) {
        if (size >= cap) {
            cap *= 2;
            arr = (double*)realloc(arr, cap * sizeof(double));
        }
        arr[size++] = (double)i;
        i++;
    }
    
    double end = get_time();
    if (size != 1000000 || arr[size - 1] != 999999.0) {
        fprintf(stderr, "  [FAIL] verify arrayPush size=%zu\n", size);
        exit(1);
    }
    printf("  [PASS] verify arrayPush = %zu\n", size);
    double sec = end - start;
    double ops = limit / sec;
    printResult("Array Push", ops, sec);
    free(arr);
}

void benchStruct() {
    long long limit = 50000000;
    Obj o = {0};
    double total = 0.0;
    double start = get_time();

    for (long long i = 0; i < limit; ++i) {
        o.val = (double)i;
        total += o.val;
    }

    double end = get_time();
    if (total != 1249999975000000.0 || o.val != 49999999.0) {
        fprintf(stderr, "  [FAIL] verify structAccess total=%.17g field=%.17g\n", total, o.val);
        exit(1);
    }
    printf("  [PASS] verify structAccess = %.17g\n", total);
    double sec = end - start;
    double ops = limit / sec;
    printResult("Struct Access", ops, sec);
}

int main() {
    printf(">>> C (GCC optimized) Benchmark Suite <<<\n");
    printHeader();
    benchInt();
    benchDouble();
    benchString();
    benchArray();
    benchStruct();
    printf("  -------------------------------------------------------------\n");
    printf("\n");
    return 0;
}
