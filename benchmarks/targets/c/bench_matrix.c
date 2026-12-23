#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MOD 1000003LL
#define TARGET_COUNT 4

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int64_t op_noop(int64_t n, int64_t seed) {
    (void)n;
    (void)seed;
    return 0;
}

static int64_t op_int_mix(int64_t n, int64_t seed) {
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        acc = (acc * 7 + (i % 97) + seed) % MOD;
    }
    return acc;
}

static int64_t op_int_divmod(int64_t n, int64_t seed) {
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        int64_t a = i * 37 + seed;
        int64_t b = (i % 89) + 7;
        acc = (acc + a / b + a % b) % MOD;
    }
    return acc;
}

static int64_t op_float_ops(int64_t n, int64_t seed) {
    (void)seed;
    double val = 0.0;
    for (int64_t i = 0; i < n; i++) {
        val = val + 1.5;
    }
    return ((int64_t)val) % MOD;
}

static int64_t op_array_sum(int64_t n, int64_t seed) {
    int64_t *arr = malloc((size_t)n * sizeof(int64_t));
    int64_t sum = 0;
    for (int64_t i = 0; i < n; i++) {
        arr[i] = (i * 3 + seed) % 101;
        sum = (sum + arr[i]) % MOD;
    }
    free(arr);
    return sum;
}

static int64_t op_array_map(int64_t n, int64_t seed) {
    int64_t *arr = malloc((size_t)n * sizeof(int64_t));
    for (int64_t i = 0; i < n; i++) {
        arr[i] = (i + seed) % 1000;
    }
    int64_t sum = 0;
    for (int64_t i = 0; i < n; i++) {
        arr[i] = (arr[i] * 5 + 3) % MOD;
        sum = (sum + arr[i]) % MOD;
    }
    free(arr);
    return sum;
}

static int64_t op_array_sort(int64_t n, int64_t seed) {
    int64_t *arr = malloc((size_t)n * sizeof(int64_t));
    for (int64_t i = 0; i < n; i++) {
        arr[i] = (i * 73 + seed * 19) % 1009;
    }
    for (int64_t i = 1; i < n; i++) {
        int64_t key = arr[i];
        int64_t j = i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        acc = (acc + arr[i] * (i % 13 + 1)) % MOD;
    }
    free(arr);
    return acc;
}

static int64_t op_array_matmul(int64_t n, int64_t seed) {
    size_t cells = (size_t)(n * n);
    int64_t *a = malloc(cells * sizeof(int64_t));
    int64_t *b = malloc(cells * sizeof(int64_t));
    int64_t *c = malloc(cells * sizeof(int64_t));
    for (int64_t i = 0; i < n; i++) {
        for (int64_t j = 0; j < n; j++) {
            a[i * n + j] = (i * n + j + seed) % 17;
            b[i * n + j] = (i * 7 + j * 3 + seed) % 13;
            c[i * n + j] = 0;
        }
    }
    for (int64_t i = 0; i < n; i++) {
        for (int64_t k = 0; k < n; k++) {
            int64_t av = a[i * n + k];
            for (int64_t j = 0; j < n; j++) {
                c[i * n + j] = (c[i * n + j] + av * b[k * n + j]) % MOD;
            }
        }
    }
    int64_t acc = 0;
    for (size_t index = 0; index < cells; index++) {
        acc = (acc + c[index]) % MOD;
    }
    free(a);
    free(b);
    free(c);
    return acc;
}

static int64_t op_array_stencil(int64_t n, int64_t seed) {
    int64_t *a = malloc((size_t)n * sizeof(int64_t));
    int64_t *b = malloc((size_t)n * sizeof(int64_t));
    for (int64_t i = 0; i < n; i++) {
        a[i] = (i * 5 + seed) % 97;
    }
    for (int pass = 0; pass < 4; pass++) {
        for (int64_t i = 0; i < n; i++) {
            int64_t left = a[(i + n - 1) % n];
            int64_t right = a[(i + 1) % n];
            b[i] = (a[i] + left + right) % MOD;
        }
        int64_t *tmp = a;
        a = b;
        b = tmp;
    }
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        acc = (acc + a[i]) % MOD;
    }
    free(a);
    free(b);
    return acc;
}

static int64_t op_string_append(int64_t n, int64_t seed) {
    (void)seed;
    size_t len = (size_t)(n * 2);
    char *s = malloc(len + 1);
    size_t pos = 0;
    for (int64_t i = 0; i < n; i++) {
        s[pos++] = 'a';
        s[pos++] = 'b';
    }
    s[pos] = '\0';
    int64_t checksum = 5381;
    for (size_t i = 0; i < len; i++) {
        checksum = (checksum * 33 + (unsigned char)s[i]) % MOD;
    }
    free(s);
    return checksum;
}

static int64_t op_string_hash(int64_t n, int64_t seed) {
    int64_t h = 5381;
    for (int64_t i = 0; i < n; i++) {
        int64_t byte = ((i * 17 + seed) % 26) + 65;
        h = (h * 33 + byte) % MOD;
    }
    return h;
}

static int64_t op_string_split_join(int64_t n, int64_t seed) {
    (void)seed;
    size_t cap = (size_t)(n * 10 + 32);
    char *text = malloc(cap);
    size_t len = 0;
    for (int64_t i = 0; i < n; i++) {
        len += (size_t)snprintf(text + len, cap - len, "%lld%s", (long long)i,
                                i + 1 < n ? "," : "");
    }
    char **parts = malloc((size_t)n * sizeof(char *));
    size_t count = 0;
    char *start = text;
    for (char *p = text;; p++) {
        if (*p == ',' || *p == '\0') {
            char saved = *p;
            *p = '\0';
            parts[count++] = start;
            start = p + 1;
            if (saved == '\0') {
                break;
            }
        }
    }
    char *joined = malloc(len + (size_t)n + 2);
    size_t jlen = 0;
    for (size_t i = 0; i < count; i++) {
        size_t plen = strlen(parts[i]);
        memcpy(joined + jlen, parts[i], plen);
        jlen += plen;
        if (i + 1 < count) {
            joined[jlen++] = '|';
        }
    }
    joined[jlen] = '\0';
    int64_t checksum = 5381;
    for (size_t i = 0; i < jlen; i++) {
        checksum = (checksum * 33 + (unsigned char)joined[i]) % MOD;
    }
    free(joined);
    free(parts);
    free(text);
    return checksum;
}

static uint64_t hash_i64(int64_t key) {
    uint64_t x = (uint64_t)key + 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static int64_t op_map_int(int64_t n, int64_t seed) {
    size_t cap = 8;
    while (cap < (size_t)n * 4) {
        cap <<= 1;
    }
    int64_t *keys = malloc(cap * sizeof(int64_t));
    int64_t *vals = malloc(cap * sizeof(int64_t));
    unsigned char *used = calloc(cap, 1);
    for (size_t i = 0; i < cap; i++) {
        keys[i] = -1;
    }
    for (int64_t i = 0; i < n; i++) {
        size_t slot = (size_t)hash_i64(i) & (cap - 1);
        while (used[slot]) {
            slot = (slot + 1) & (cap - 1);
        }
        used[slot] = 1;
        keys[slot] = i;
        vals[slot] = (i * 7 + seed) % 1000;
    }
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        size_t slot = (size_t)hash_i64(i) & (cap - 1);
        while (used[slot] && keys[slot] != i) {
            slot = (slot + 1) & (cap - 1);
        }
        if (!used[slot]) {
            fprintf(stderr, "map_int lookup failed\n");
            exit(1);
        }
        acc = (acc + vals[slot]) % MOD;
    }
    free(keys);
    free(vals);
    free(used);
    return acc;
}

static uint64_t hash_bytes(const char *data) {
    uint64_t h = 1469598103934665603ULL;
    while (*data) {
        h ^= (unsigned char)*data++;
        h *= 1099511628211ULL;
    }
    return h;
}

static int64_t op_map_string(int64_t n, int64_t seed) {
    size_t cap = 8;
    while (cap < (size_t)n * 4) {
        cap <<= 1;
    }
    char (*keys)[32] = calloc(cap, 32);
    int64_t *vals = calloc(cap, sizeof(int64_t));
    unsigned char *used = calloc(cap, 1);
    for (int64_t i = 0; i < n; i++) {
        char key[32];
        snprintf(key, sizeof(key), "k%lld", (long long)i);
        size_t slot = (size_t)hash_bytes(key) & (cap - 1);
        while (used[slot]) {
            slot = (slot + 1) & (cap - 1);
        }
        used[slot] = 1;
        strcpy(keys[slot], key);
        vals[slot] = (i * 3 + seed) % 1000;
    }
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        char key[32];
        snprintf(key, sizeof(key), "k%lld", (long long)i);
        size_t slot = (size_t)hash_bytes(key) & (cap - 1);
        while (used[slot] && strcmp(keys[slot], key) != 0) {
            slot = (slot + 1) & (cap - 1);
        }
        if (!used[slot]) {
            fprintf(stderr, "map_string lookup failed\n");
            exit(1);
        }
        acc = (acc + vals[slot]) % MOD;
    }
    free(keys);
    free(vals);
    free(used);
    return acc;
}

static int64_t op_queue_ops(int64_t n, int64_t seed) {
    int64_t *queue = malloc((size_t)n * sizeof(int64_t));
    size_t head = 0;
    size_t tail = 0;
    for (int64_t i = 0; i < n; i++) {
        queue[tail++] = (i * 3 + seed) % 1000;
    }
    int64_t acc = 0;
    while (head < tail) {
        acc = (acc + queue[head++]) % MOD;
    }
    free(queue);
    return acc;
}

static int64_t fib(int64_t n) {
    if (n < 2) {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}

static int64_t op_control_fib(int64_t n, int64_t seed) {
    (void)seed;
    return fib(n) % MOD;
}

static int64_t call_helper(int64_t x, int64_t seed) {
    return (x * 5 + seed + 1) % MOD;
}

static int64_t call_step(int64_t x, int64_t seed) {
    return call_helper(x, seed);
}

static int64_t op_control_call(int64_t n, int64_t seed) {
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        acc = call_step(acc, seed);
    }
    return acc;
}

static int64_t op_alloc_churn(int64_t n, int64_t seed) {
    (void)seed;
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        int64_t *tmp = malloc(3 * sizeof(int64_t));
        tmp[0] = i % 7;
        tmp[1] = i % 11;
        tmp[2] = i % 13;
        acc = (acc + tmp[0] + tmp[1] + tmp[2]) % MOD;
        free(tmp);
    }
    return acc;
}

static int64_t op_algo_sieve(int64_t n, int64_t seed) {
    (void)seed;
    unsigned char *composite = calloc((size_t)n + 1, 1);
    int64_t count = 0;
    int64_t sum_mod = 0;
    for (int64_t i = 2; i <= n; i++) {
        if (!composite[i]) {
            count++;
            sum_mod = (sum_mod + i) % MOD;
            if (i * i <= n) {
                for (int64_t j = i * i; j <= n; j += i) {
                    composite[j] = 1;
                }
            }
        }
    }
    free(composite);
    return (count + sum_mod) % MOD;
}

static int64_t op_algo_knapsack(int64_t n, int64_t seed) {
    int64_t capacity = n * 4;
    int64_t *dp = calloc((size_t)capacity + 1, sizeof(int64_t));
    for (int64_t i = 0; i < n; i++) {
        int64_t weight = (i * 7 + seed) % 20 + 1;
        int64_t value = (i * 13 + seed) % 50 + 1;
        for (int64_t w = capacity; w >= weight; w--) {
            int64_t cand = dp[w - weight] + value;
            if (cand > dp[w]) {
                dp[w] = cand;
            }
        }
    }
    int64_t result = dp[capacity] % MOD;
    free(dp);
    return result;
}

static int64_t op_algo_lcs(int64_t n, int64_t seed) {
    char *a = malloc((size_t)n);
    char *b = malloc((size_t)n);
    for (int64_t i = 0; i < n; i++) {
        a[i] = (char)('A' + ((i * 7 + seed) % 4));
        b[i] = (char)('A' + ((i * 11 + seed * 3) % 4));
    }
    int64_t *prev = calloc((size_t)n + 1, sizeof(int64_t));
    int64_t *cur = calloc((size_t)n + 1, sizeof(int64_t));
    for (int64_t i = 1; i <= n; i++) {
        cur[0] = 0;
        for (int64_t j = 1; j <= n; j++) {
            if (a[i - 1] == b[j - 1]) {
                cur[j] = prev[j - 1] + 1;
            } else {
                int64_t left = cur[j - 1];
                int64_t up = prev[j];
                cur[j] = left > up ? left : up;
            }
        }
        int64_t *swap = prev;
        prev = cur;
        cur = swap;
    }
    int64_t result = prev[n] % MOD;
    free(a);
    free(b);
    free(prev);
    free(cur);
    return result;
}

static int64_t op_crypto_lcg(int64_t n, int64_t seed) {
    int64_t state = seed + 1;
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        state = (state * 48271 + 1) % 2147483647LL;
        acc = (acc + state % MOD) % MOD;
    }
    return acc;
}

static int64_t op_io_file(int64_t n, int64_t seed) {
    char path[128];
    snprintf(path, sizeof(path), "/tmp/neva_bench_io_%ld_%lld.tmp",
             (long)getpid(), (long long)seed);
    char *write_buf = malloc((size_t)n);
    char *read_buf = malloc((size_t)n);
    for (int64_t i = 0; i < n; i++) {
        write_buf[i] = (char)('A' + ((i * 7 + seed) % 26));
    }
    FILE *out = fopen(path, "wb");
    if (!out || fwrite(write_buf, 1, (size_t)n, out) != (size_t)n) {
        fprintf(stderr, "io_file write failed\n");
        exit(1);
    }
    fclose(out);
    FILE *in = fopen(path, "rb");
    if (!in) {
        fprintf(stderr, "io_file reopen failed\n");
        exit(1);
    }
    size_t got = fread(read_buf, 1, (size_t)n, in);
    fclose(in);
    remove(path);
    if (got != (size_t)n) {
        fprintf(stderr, "io_file read length mismatch\n");
        exit(1);
    }
    int64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        acc = (acc + (unsigned char)read_buf[i]) % MOD;
    }
    int64_t result = (acc + (int64_t)got) % MOD;
    free(write_buf);
    free(read_buf);
    return result;
}

typedef struct {
    int64_t worker;
    int64_t n;
    int64_t seed;
    int64_t result;
} thread_args_t;

static void *thread_worker(void *raw) {
    thread_args_t *args = raw;
    int64_t acc = 0;
    for (int64_t i = 0; i < args->n; i++) {
        int64_t value = (i * (args->worker + 1) + args->seed) % 1000;
        acc = (acc + value) % MOD;
    }
    args->result = acc;
    return NULL;
}

static int64_t op_thread_parallel(int64_t n, int64_t seed) {
    pthread_t threads[TARGET_COUNT];
    thread_args_t args[TARGET_COUNT];
    for (int k = 0; k < TARGET_COUNT; k++) {
        args[k].worker = k;
        args[k].n = n;
        args[k].seed = seed;
        args[k].result = 0;
        if (pthread_create(&threads[k], NULL, thread_worker, &args[k]) != 0) {
            fprintf(stderr, "pthread_create failed\n");
            exit(1);
        }
    }
    int64_t total = 0;
    for (int k = 0; k < TARGET_COUNT; k++) {
        pthread_join(threads[k], NULL);
        total = (total + args[k].result) % MOD;
    }
    return total;
}

static int64_t run_op(const char *op, int64_t n, int64_t seed) {
    if (strcmp(op, "noop") == 0) return op_noop(n, seed);
    if (strcmp(op, "int_mix") == 0) return op_int_mix(n, seed);
    if (strcmp(op, "int_divmod") == 0) return op_int_divmod(n, seed);
    if (strcmp(op, "float_ops") == 0) return op_float_ops(n, seed);
    if (strcmp(op, "array_sum") == 0) return op_array_sum(n, seed);
    if (strcmp(op, "array_map") == 0) return op_array_map(n, seed);
    if (strcmp(op, "array_sort") == 0) return op_array_sort(n, seed);
    if (strcmp(op, "array_matmul") == 0) return op_array_matmul(n, seed);
    if (strcmp(op, "array_stencil") == 0) return op_array_stencil(n, seed);
    if (strcmp(op, "string_append") == 0) return op_string_append(n, seed);
    if (strcmp(op, "string_hash") == 0) return op_string_hash(n, seed);
    if (strcmp(op, "string_split_join") == 0) return op_string_split_join(n, seed);
    if (strcmp(op, "map_int") == 0) return op_map_int(n, seed);
    if (strcmp(op, "map_string") == 0) return op_map_string(n, seed);
    if (strcmp(op, "queue_ops") == 0) return op_queue_ops(n, seed);
    if (strcmp(op, "control_fib") == 0) return op_control_fib(n, seed);
    if (strcmp(op, "control_call") == 0) return op_control_call(n, seed);
    if (strcmp(op, "alloc_churn") == 0) return op_alloc_churn(n, seed);
    if (strcmp(op, "algo_sieve") == 0) return op_algo_sieve(n, seed);
    if (strcmp(op, "algo_knapsack") == 0) return op_algo_knapsack(n, seed);
    if (strcmp(op, "algo_lcs") == 0) return op_algo_lcs(n, seed);
    if (strcmp(op, "crypto_lcg") == 0) return op_crypto_lcg(n, seed);
    if (strcmp(op, "io_file") == 0) return op_io_file(n, seed);
    if (strcmp(op, "thread_parallel") == 0) return op_thread_parallel(n, seed);
    fprintf(stderr, "unknown op: %s\n", op);
    exit(2);
}

int main(void) {
    char line[256];
    while (fgets(line, sizeof(line), stdin)) {
        char op[32];
        long long n = 0;
        long long seed = 0;
        if (sscanf(line, "%31s %lld %lld", op, &n, &seed) != 3) {
            continue;
        }
        int64_t warm = run_op(op, n, seed);
        int64_t start = now_ns();
        int64_t checksum = run_op(op, n, seed);
        int64_t elapsed = now_ns() - start;
        if (elapsed <= 0) {
            elapsed = 1;
        }
        if (warm != checksum) {
            fprintf(stderr, "warmup mismatch for %s\n", op);
            return 1;
        }
        if (checksum < 0 || checksum >= MOD) {
            fprintf(stderr, "checksum out of range for %s\n", op);
            return 1;
        }
        printf("%s %lld %lld %lld %lld\n", op, n, seed, (long long)checksum,
               (long long)elapsed);
        fflush(stdout);
    }
    return 0;
}
