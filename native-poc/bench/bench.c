// C versions of the workloads. Usage: bench <workload> <n>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

__attribute__((noinline)) static int64_t calculate(int64_t n) {
    int64_t result = 0;
    for (int64_t i = 0; i < n; i++) result += i;
    return result;
}

__attribute__((noinline)) static int64_t mix(int64_t n) {
    int64_t r = 1;
    for (int64_t i = 0; i < n; i++) r = (r + (i ^ (r >> 3))) & 0x3FFFFFFF;
    return r;
}

__attribute__((noinline)) static int64_t mandel(int64_t size, int64_t max_iter) {
    int64_t inside = 0;
    for (int64_t y = 0; y < size; y++) {
        double ci = 2.0 * y / size - 1.0;
        for (int64_t x = 0; x < size; x++) {
            double cr = 2.0 * x / size - 1.5;
            double zr = 0.0, zi = 0.0;
            int64_t i = 0;
            while (i < max_iter && zr * zr + zi * zi <= 4.0) {
                double t = zr * zr - zi * zi + cr;
                zi = 2.0 * zr * zi + ci;
                zr = t;
                i++;
            }
            if (i == max_iter) inside++;
        }
    }
    return inside;
}

__attribute__((noinline)) static int64_t fib(int64_t n) {
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

__attribute__((noinline)) static int64_t step(int64_t x) {
    return (x * 3 + 1) & 0xFFFF;
}

__attribute__((noinline)) static int64_t calls(int64_t n) {
    int64_t s = 0;
    for (int64_t i = 0; i < n; i++) s = (s + step(i)) & 0x3FFFFFFF;
    return s;
}

__attribute__((noinline)) static int64_t sieve(int64_t n) {
    unsigned char *flags = malloc(n + 1);
    memset(flags, 1, n + 1);
    int64_t count = 0;
    for (int64_t i = 2; i <= n; i++) {
        if (flags[i]) {
            count++;
            for (int64_t j = i * i; j <= n; j += i) flags[j] = 0;
        }
    }
    free(flags);
    return count;
}

__attribute__((noinline)) static int64_t arrays(int64_t n) {
    int64_t *a = calloc(n, sizeof(int64_t));
    double *f = calloc(n, sizeof(double));
    for (int64_t i = 0; i < n; i++) {
        a[i] = (i * 7) & 1023;
        f[i] = i * 0.5;
    }
    double d = 0.0;
    for (int64_t r = 0; r < 10; r++) {
        for (int64_t i = 1; i < n; i++) {
            a[i] = (a[i] + a[i - 1]) & 0xFFFF;
            d += f[i] * a[i];
        }
    }
    int64_t res = a[n - 1] + (int64_t)(d / 1e6);
    free(a);
    free(f);
    return res;
}

int main(int argc, char **argv) {
    if (argc < 3) return 1;
    int64_t n = atoll(argv[2]), r = 0;
    double t = now_ms();
    if (!strcmp(argv[1], "sum")) r = calculate(n);
    else if (!strcmp(argv[1], "mix")) r = mix(n);
    else if (!strcmp(argv[1], "mandel")) r = mandel(n, 200);
    else if (!strcmp(argv[1], "fib")) r = fib(n);
    else if (!strcmp(argv[1], "sieve")) r = sieve(n);
    else if (!strcmp(argv[1], "calls")) r = calls(n);
    else if (!strcmp(argv[1], "arrays")) r = arrays(n);
    else return 1;
    t = now_ms() - t;
    printf("result=%lld kernel_ms=%.3f\n", (long long)r, t);
    return 0;
}
