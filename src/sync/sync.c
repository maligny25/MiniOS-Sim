#define _POSIX_C_SOURCE 200809L
#include "sync.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_THREADS 64

typedef struct {
    long long iterations;
    int unsafe;
    long long counter;
    pthread_mutex_t mtx;
} RaceCtx;

static int parse_ll(const char *str, long long *out) {
    char *endptr = NULL;
    long long val = strtoll(str, &endptr, 10);
    if (str[0] == '\0' || *endptr != '\0' || val <= 0) return 0;
    *out = val;
    return 1;
}

static void *race_worker(void *arg) {
    RaceCtx *ctx = (RaceCtx *)arg;
    for (long long i = 0; i < ctx->iterations; i++) {
        if (ctx->unsafe) {
            ctx->counter++;
        } else {
            pthread_mutex_lock(&ctx->mtx);
            ctx->counter++;
            pthread_mutex_unlock(&ctx->mtx);
        }
    }
    return NULL;
}

static int run_sync_race(int argc, char *argv[]) {
    long long num_threads = 4;
    long long iterations = 100000;
    int unsafe = 0;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_threads) || num_threads > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid thread count (-t must be 1..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-n") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &iterations)) {
                fprintf(stderr, "Error: Invalid iteration count (-n).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--unsafe") == 0) {
            unsafe = 1;
        } else {
            fprintf(stderr, "Error: Unknown flag '%s' for sync race.\n", argv[i]);
            return 1;
        }
    }

    RaceCtx ctx;
    ctx.iterations = iterations;
    ctx.unsafe = unsafe;
    ctx.counter = 0;
    pthread_mutex_init(&ctx.mtx, NULL);

    pthread_t threads[MAX_THREADS];
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (long long t = 0; t < num_threads; t++) {
        if (pthread_create(&threads[t], NULL, race_worker, &ctx) != 0) {
            fprintf(stderr, "Error: Failed to create thread.\n");
            pthread_mutex_destroy(&ctx.mtx);
            return 1;
        }
    }

    for (long long t=0; t < num_threads; t++) {
        pthread_join(threads[t], NULL);
    }

    clock_gettime(CLOCK_MONOTONIC, &end);
    pthread_mutex_destroy(&ctx.mtx);

    double elapsed = (double) (end.tv_sec - start.tv_sec) +
                     (double) (end.tv_nsec - start.tv_nsec) / 1e9;
    long long expected = num_threads * iterations;

    printf("Mode: %s | Threads: %lld | Iterations: %lld\n",
            unsafe ? "unsafe" : "mutex", num_threads, iterations);
    printf("Expected: %lld | Actual: %lld | Elapsed: %.6f s\n",
            expected, ctx.counter, elapsed);
    
    return 0;
}

int run_sync(int argc, char *argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Error: Usage: ./minios sync <race|pc|philo|rw> [options]\n");
        return 1;
    }

    if (strcmp(argv[2], "race") == 0) {
        return run_sync_race(argc, argv);
    }

    fprintf(stderr, "Error: Unknown sync subcommand '%s'.\n", argv[2]);
    return 1;
}