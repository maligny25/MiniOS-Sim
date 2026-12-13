#define _POSIX_C_SOURCE 200809L
#include "csem.h"
#include "sync.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_THREADS 64

typedef struct {
    int *buffer;
    int capacity;
    int head;
    int tail;
    int count;

    long long total_items;
    long long next_produce_id;
    long long produced_count;
    long long consumed_count;
    long long produced_sum;
    long long consumed_sum;

    unsigned int seed;
    int use_seed;
    struct timespec start_ts;

    pthread_mutex_t buf_mtx;
    pthread_mutex_t state_mtx;
    pthread_mutex_t log_mtx;
    csem_t empty_slots;
    csem_t filled_slots;
} PcCtx;

typedef struct {
    int id;
    PcCtx *ctx;
} PcWorkerArg;

typedef struct {
    long long iterations;
    int unsafe;
    long long counter;
    pthread_mutex_t mtx;
} RaceCtx;

typedef enum {
    PHILO_NAIVE = 0,
    PHILO_ORDERED = 1,
    PHILO_WAITER = 2
} PhiloStrategy;

typedef struct {
    int num_philos;
    long long meals_per_philo;
    PhiloStrategy strategy;
    unsigned int seed;
    int use_seed;

    pthread_mutex_t *forks;
    pthread_mutex_t state_mtx;
    csem_t waiter_sem;

    int *holding_fork;
    int *waiting_fork;
    long long *meals_by_philo;
    double *max_wait_sec;
    long long total_meals_eaten;
} PhiloCtx;

typedef struct {
    int id;
    PhiloCtx *ctx;
} PhiloArg;

typedef struct {
    int num_readers;
    int num_writers;
    long long ops_per_thread;
    int writer_pref;
    unsigned int seed;
    int use_seed;
    struct timespec start_ts;

    long long shared_data;
    long long total_reads;
    long long total_writes;

    int active_readers;
    int active_writers;
    int waiting_writers;
    int writer_gate_closed;

    int max_simultaneous_readers;
    double longest_writer_wait_sec;

    pthread_mutex_t r_mtx;
    pthread_mutex_t w_mtx;
    pthread_mutex_t inv_mtx;
    pthread_mutex_t log_mtx;
    csem_t rw_sem;
    csem_t read_try;

    int trace_order;
    char order_log[64];
    int order_len;
} RwCtx;

typedef struct {
    int id;
    RwCtx *ctx;
} RwWorkerArg;

typedef struct {
    RwCtx *ctx;
    const char *label;
    int hold_ms;
} RwTraceArg;

static int parse_ll(const char *str, long long *out) {
    char *endptr = NULL;
    long long val = strtoll(str, &endptr, 10);
    if (str[0] == '\0' || *endptr != '\0' || val <= 0) return 0;
    *out = val;
    return 1;
}

static int parse_seed_u32(const char *str, unsigned int *out) {
    char *endptr = NULL;
    long long val = strtoll(str, &endptr, 10);
    if (str[0] == '\0' || *endptr != '\0' || val < 0) return 0;
    *out = (unsigned int)val;
    return 1;
}

static double elapsed_since(const struct timespec *start) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)(now.tv_sec - start->tv_sec) +
           (double)(now.tv_nsec - start->tv_nsec) / 1e9;
}

static void random_brief_sleep(unsigned int *rng_state, int enabled) {
    if (!enabled) return;
    unsigned int us = (unsigned int)(rand_r(rng_state) % 400);
    if (us > 0) {
        struct timespec req = {0, (long)us * 1000L};
        nanosleep(&req, NULL);
    }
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
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (long long t = 0; t < num_threads; t++) {
        if (pthread_create(&threads[t], NULL, race_worker, &ctx) != 0) {
            fprintf(stderr, "Error: Failed to create thread.\n");
            pthread_mutex_destroy(&ctx.mtx);
            return 1;
        }
    }

    for (long long t = 0; t < num_threads; t++) {
        pthread_join(threads[t], NULL);
    }

    double elapsed = elapsed_since(&start);
    pthread_mutex_destroy(&ctx.mtx);

    long long expected = num_threads * iterations;

    printf("Mode: %s | Threads: %lld | Iterations: %lld\n",
           unsafe ? "unsafe" : "mutex", num_threads, iterations);
    printf("Expected: %lld | Actual: %lld | Elapsed: %.6f s\n",
           expected, ctx.counter, elapsed);

    return 0;
}

static void *pc_producer(void *arg) {
    PcWorkerArg *warg = (PcWorkerArg *)arg;
    PcCtx *ctx = warg->ctx;
    unsigned int rng = ctx->seed ^ (unsigned int)(warg->id * 7919 + 17);

    while (1) {
        pthread_mutex_lock(&ctx->state_mtx);
        if (ctx->next_produce_id > ctx->total_items) {
            pthread_mutex_unlock(&ctx->state_mtx);
            break;
        }
        long long item = ctx->next_produce_id++;
        pthread_mutex_unlock(&ctx->state_mtx);

        random_brief_sleep(&rng, ctx->use_seed);
        csem_wait(&ctx->empty_slots);

        pthread_mutex_lock(&ctx->buf_mtx);
        assert(ctx->count >= 0 && ctx->count < ctx->capacity);
        ctx->buffer[ctx->tail] = (int)item;
        ctx->tail = (ctx->tail + 1) % ctx->capacity;
        ctx->count++;
        int cur_count = ctx->count;
        assert(cur_count >= 1 && cur_count <= ctx->capacity);
        ctx->produced_count++;
        ctx->produced_sum += item;
        pthread_mutex_unlock(&ctx->buf_mtx);

        pthread_mutex_lock(&ctx->log_mtx);
        printf("[%.4f] P%d put item %lld (count=%d/%d)\n",
               elapsed_since(&ctx->start_ts), warg->id, item, cur_count, ctx->capacity);
        pthread_mutex_unlock(&ctx->log_mtx);

        csem_post(&ctx->filled_slots);
    }
    return NULL;
}

static void *pc_consumer(void *arg) {
    PcWorkerArg *warg = (PcWorkerArg *)arg;
    PcCtx *ctx = warg->ctx;
    unsigned int rng = ctx->seed ^ (unsigned int)(warg->id * 6271 + 31);

    while (1) {
        random_brief_sleep(&rng, ctx->use_seed);
        csem_wait(&ctx->filled_slots);

        pthread_mutex_lock(&ctx->buf_mtx);
        if (ctx->consumed_count >= ctx->total_items) {
            pthread_mutex_unlock(&ctx->buf_mtx);
            csem_post(&ctx->filled_slots);
            break;
        }
        assert(ctx->count >= 1 && ctx->count <= ctx->capacity);
        int item = ctx->buffer[ctx->head];
        ctx->head = (ctx->head + 1) % ctx->capacity;
        ctx->count--;
        int cur_count = ctx->count;
        assert(cur_count >= 0 && cur_count < ctx->capacity);
        ctx->consumed_count++;
        ctx->consumed_sum += item;
        pthread_mutex_unlock(&ctx->buf_mtx);

        pthread_mutex_lock(&ctx->log_mtx);
        printf("[%.4f] C%d take item %d (count=%d/%d)\n",
               elapsed_since(&ctx->start_ts), warg->id, item, cur_count, ctx->capacity);
        pthread_mutex_unlock(&ctx->log_mtx);

        csem_post(&ctx->empty_slots);
    }
    return NULL;
}

static int run_sync_pc(int argc, char *argv[]) {
    long long num_prod = 2;
    long long num_cons = 2;
    long long buf_cap = 8;
    long long total_items = 1000;
    unsigned int seed = 0;
    int use_seed = 0;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_prod) || num_prod > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid producer count (-p must be 1..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-c") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_cons) || num_cons > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid consumer count (-c must be 1..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-b") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &buf_cap) || buf_cap > 65536) {
                fprintf(stderr, "Error: Invalid buffer size (-b must be 1..65536).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-n") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &total_items)) {
                fprintf(stderr, "Error: Invalid item count (-n).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--seed") == 0) {
            if (i + 1 >= argc || !parse_seed_u32(argv[i + 1], &seed)) {
                fprintf(stderr, "Error: Invalid seed (--seed).\n");
                return 1;
            }
            use_seed = 1;
            i++;
        } else {
            fprintf(stderr, "Error: Unknown flag '%s' for sync pc.\n", argv[i]);
            return 1;
        }
    }

    PcCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.capacity = (int)buf_cap;
    ctx.total_items = total_items;
    ctx.next_produce_id = 1;
    ctx.seed = seed;
    ctx.use_seed = use_seed;
    ctx.buffer = malloc(sizeof(int) * (size_t)ctx.capacity);
    if (!ctx.buffer) {
        fprintf(stderr, "Error: Out of memory.\n");
        return 1;
    }

    pthread_mutex_init(&ctx.buf_mtx, NULL);
    pthread_mutex_init(&ctx.state_mtx, NULL);
    pthread_mutex_init(&ctx.log_mtx, NULL);
    csem_init(&ctx.empty_slots, ctx.capacity);
    csem_init(&ctx.filled_slots, 0);

    pthread_t prods[MAX_THREADS];
    pthread_t cons[MAX_THREADS];
    PcWorkerArg prod_args[MAX_THREADS];
    PcWorkerArg cons_args[MAX_THREADS];

    clock_gettime(CLOCK_MONOTONIC, &ctx.start_ts);

    for (long long p = 0; p < num_prod; p++) {
        prod_args[p].id = (int)(p + 1);
        prod_args[p].ctx = &ctx;
        pthread_create(&prods[p], NULL, pc_producer, &prod_args[p]);
    }
    for (long long c = 0; c < num_cons; c++) {
        cons_args[c].id = (int)(c + 1);
        cons_args[c].ctx = &ctx;
        pthread_create(&cons[c], NULL, pc_consumer, &cons_args[c]);
    }

    for (long long p = 0; p < num_prod; p++) {
        pthread_join(prods[p], NULL);
    }
    for (long long c = 0; c < num_cons; c++) {
        csem_post(&ctx.filled_slots);
    }
    for (long long c = 0; c < num_cons; c++) {
        pthread_join(cons[c], NULL);
    }

    double elapsed = elapsed_since(&ctx.start_ts);
    long long expected_sum = total_items * (total_items + 1) / 2;

    assert(ctx.count == 0);
    assert(ctx.produced_count == total_items);
    assert(ctx.consumed_count == total_items);
    assert(ctx.consumed_sum == expected_sum);

    printf("Producers: %lld | Consumers: %lld | Buffer: %lld | Items: %lld\n",
           num_prod, num_cons, buf_cap, total_items);
    printf("Produced: %lld (sum=%lld) | Consumed: %lld (sum=%lld) | ExpectedSum: %lld | Elapsed: %.6f s\n",
           ctx.produced_count, ctx.produced_sum, ctx.consumed_count, ctx.consumed_sum, expected_sum, elapsed);

    csem_destroy(&ctx.empty_slots);
    csem_destroy(&ctx.filled_slots);
    pthread_mutex_destroy(&ctx.buf_mtx);
    pthread_mutex_destroy(&ctx.state_mtx);
    pthread_mutex_destroy(&ctx.log_mtx);
    free(ctx.buffer);

    return 0;
}

static void *philo_worker(void *arg) {
    PhiloArg *parg = (PhiloArg *)arg;
    int id = parg->id;
    PhiloCtx *ctx = parg->ctx;
    unsigned int rng = ctx->seed ^ (unsigned int)(id * 3571 + 11);

    int left = id;
    int right = (id + 1) % ctx->num_philos;

    if (ctx->strategy == PHILO_NAIVE) {
        for (long long m = 0; m < ctx->meals_per_philo; m++) {
            pthread_mutex_lock(&ctx->state_mtx);
            ctx->waiting_fork[id] = left;
            pthread_mutex_unlock(&ctx->state_mtx);

            pthread_mutex_lock(&ctx->forks[left]);

            pthread_mutex_lock(&ctx->state_mtx);
            ctx->holding_fork[id] = left;
            ctx->waiting_fork[id] = right;
            pthread_mutex_unlock(&ctx->state_mtx);

            struct timespec tiny = {0, 1000000L};
            nanosleep(&tiny, NULL);

            pthread_mutex_lock(&ctx->forks[right]);

            pthread_mutex_lock(&ctx->state_mtx);
            ctx->waiting_fork[id] = -1;
            ctx->meals_by_philo[id]++;
            ctx->total_meals_eaten++;
            pthread_mutex_unlock(&ctx->state_mtx);

            pthread_mutex_unlock(&ctx->forks[right]);

            pthread_mutex_lock(&ctx->state_mtx);
            ctx->holding_fork[id] = -1;
            pthread_mutex_unlock(&ctx->state_mtx);

            pthread_mutex_unlock(&ctx->forks[left]);
        }
        return NULL;
    }

    int first = (left < right) ? left : right;
    int second = (left < right) ? right : left;

    for (long long m = 0; m < ctx->meals_per_philo; m++) {
        random_brief_sleep(&rng, ctx->use_seed);

        struct timespec wait_start;
        clock_gettime(CLOCK_MONOTONIC, &wait_start);

        if (ctx->strategy == PHILO_WAITER) {
            csem_wait(&ctx->waiter_sem);
        }

        pthread_mutex_lock(&ctx->forks[first]);
        pthread_mutex_lock(&ctx->forks[second]);

        double waited = elapsed_since(&wait_start);

        ctx->meals_by_philo[id]++;
        pthread_mutex_lock(&ctx->state_mtx);
        if (waited > ctx->max_wait_sec[id]) {
            ctx->max_wait_sec[id] = waited;
        }
        ctx->total_meals_eaten++;
        pthread_mutex_unlock(&ctx->state_mtx);

        pthread_mutex_unlock(&ctx->forks[second]);
        pthread_mutex_unlock(&ctx->forks[first]);

        if (ctx->strategy == PHILO_WAITER) {
            csem_post(&ctx->waiter_sem);
        }
    }

    return NULL;
}

static int run_sync_philo(int argc, char *argv[]) {
    long long num_philos = 5;
    long long meals = 100;
    PhiloStrategy strategy = PHILO_ORDERED;
    unsigned int seed = 0;
    int use_seed = 0;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_philos) || num_philos < 2 || num_philos > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid philosopher count (-n must be 2..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-m") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &meals)) {
                fprintf(stderr, "Error: Invalid meal count (-m).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--strategy") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: Missing strategy after --strategy.\n");
                return 1;
            }
            if (strcmp(argv[i + 1], "naive") == 0) {
                strategy = PHILO_NAIVE;
            } else if (strcmp(argv[i + 1], "ordered") == 0) {
                strategy = PHILO_ORDERED;
            } else if (strcmp(argv[i + 1], "waiter") == 0) {
                strategy = PHILO_WAITER;
            } else {
                fprintf(stderr, "Error: Unknown strategy '%s' (expected naive|ordered|waiter).\n", argv[i + 1]);
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--deadlock") == 0) {
            strategy = PHILO_NAIVE;
        } else if (strcmp(argv[i], "--seed") == 0) {
            if (i + 1 >= argc || !parse_seed_u32(argv[i + 1], &seed)) {
                fprintf(stderr, "Error: Invalid seed (--seed).\n");
                return 1;
            }
            use_seed = 1;
            i++;
        } else {
            fprintf(stderr, "Error: Unknown flag '%s' for sync philo.\n", argv[i]);
            return 1;
        }
    }

    PhiloCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.num_philos = (int)num_philos;
    ctx.meals_per_philo = meals;
    ctx.strategy = strategy;
    ctx.seed = seed;
    ctx.use_seed = use_seed;

    ctx.forks = malloc(sizeof(pthread_mutex_t) * (size_t)ctx.num_philos);
    ctx.holding_fork = malloc(sizeof(int) * (size_t)ctx.num_philos);
    ctx.waiting_fork = malloc(sizeof(int) * (size_t)ctx.num_philos);
    ctx.meals_by_philo = calloc((size_t)ctx.num_philos, sizeof(long long));
    ctx.max_wait_sec = calloc((size_t)ctx.num_philos, sizeof(double));
    if (!ctx.forks || !ctx.holding_fork || !ctx.waiting_fork || !ctx.meals_by_philo || !ctx.max_wait_sec) {
        fprintf(stderr, "Error: Out of memory.\n");
        free(ctx.forks);
        free(ctx.holding_fork);
        free(ctx.waiting_fork);
        free(ctx.meals_by_philo);
        free(ctx.max_wait_sec);
        return 1;
    }

    for (int i = 0; i < ctx.num_philos; i++) {
        ctx.holding_fork[i] = -1;
        ctx.waiting_fork[i] = -1;
    }

    pthread_mutex_init(&ctx.state_mtx, NULL);
    csem_init(&ctx.waiter_sem, ctx.num_philos - 1);
    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_mutex_init(&ctx.forks[i], NULL);
    }

    pthread_t threads[MAX_THREADS];
    PhiloArg args[MAX_THREADS];

    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < ctx.num_philos; i++) {
        args[i].id = i;
        args[i].ctx = &ctx;
        pthread_create(&threads[i], NULL, philo_worker, &args[i]);
    }

    if (strategy == PHILO_NAIVE) {
        long long target_total = num_philos * meals;
        long long last_eaten = -1;
        int stalled_steps = 0;
        struct timespec poll_req = {0, 200000000L}; /* 200 ms */

        while (1) {
            nanosleep(&poll_req, NULL);
            pthread_mutex_lock(&ctx.state_mtx);
            long long cur_eaten = ctx.total_meals_eaten;
            if (cur_eaten >= target_total) {
                pthread_mutex_unlock(&ctx.state_mtx);
                break;
            }
            if (cur_eaten == last_eaten) {
                stalled_steps++;
            } else {
                last_eaten = cur_eaten;
                stalled_steps = 0;
            }
            if (stalled_steps >= 10) { /* 10 * 200 ms = 2.0 s ilerleme yok */
                printf("DEADLOCK suspected\n");
                for (int i = 0; i < ctx.num_philos; i++) {
                    printf("Philo %d: holds fork %d, waits for fork %d\n",
                           i, ctx.holding_fork[i], ctx.waiting_fork[i]);
                }
                pthread_mutex_unlock(&ctx.state_mtx);
                fflush(stdout);
                _exit(2);
            }
            pthread_mutex_unlock(&ctx.state_mtx);
        }
    }

    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_join(threads[i], NULL);
    }

    double elapsed = elapsed_since(&start);
    long long expected_meals = num_philos * meals;

    int all_philos_complete = 1;
    double longest_wait = 0.0;
    for (int i = 0; i < ctx.num_philos; i++) {
        if (ctx.meals_by_philo[i] != ctx.meals_per_philo) {
            all_philos_complete = 0;
        }
        if (ctx.max_wait_sec[i] > longest_wait) {
            longest_wait = ctx.max_wait_sec[i];
        }
    }

    const char *strat_name = (strategy == PHILO_WAITER) ? "waiter" :
                             (strategy == PHILO_ORDERED) ? "ordered" : "naive";

    printf("Strategy: %s | Philosophers: %d | MealsPerPhilo: %lld\n",
           strat_name, ctx.num_philos, ctx.meals_per_philo);
    printf("MealsByPhilo:");
    for (int i = 0; i < ctx.num_philos; i++) {
        printf(" P%d=%lld", i, ctx.meals_by_philo[i]);
    }
    printf("\n");
    printf("ExpectedMeals: %lld | ActualMeals: %lld | AllPhilosComplete: %s | LongestWait: %.6f s | Elapsed: %.6f s\n",
           expected_meals, ctx.total_meals_eaten,
           all_philos_complete ? "yes" : "no", longest_wait, elapsed);

    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_mutex_destroy(&ctx.forks[i]);
    }
    csem_destroy(&ctx.waiter_sem);
    pthread_mutex_destroy(&ctx.state_mtx);
    free(ctx.forks);
    free(ctx.holding_fork);
    free(ctx.waiting_fork);
    free(ctx.meals_by_philo);
    free(ctx.max_wait_sec);

    return (ctx.total_meals_eaten == expected_meals && all_philos_complete) ? 0 : 1;
}

static void rw_record_entry(RwCtx *ctx, const char *label) {
    if (!ctx->trace_order) return;
    pthread_mutex_lock(&ctx->log_mtx);
    int written = snprintf(ctx->order_log + ctx->order_len,
                           sizeof(ctx->order_log) - (size_t)ctx->order_len,
                           "%s%s", (ctx->order_len > 0) ? " -> " : "", label);
    if (written > 0) {
        ctx->order_len += written;
    }
    pthread_mutex_unlock(&ctx->log_mtx);
}

static void *rw_reader_worker(void *arg) {
    RwWorkerArg *warg = (RwWorkerArg *)arg;
    RwCtx *ctx = warg->ctx;
    unsigned int rng = ctx->seed ^ (unsigned int)(warg->id * 4099 + 19);

    for (long long i = 0; i < ctx->ops_per_thread; i++) {
        random_brief_sleep(&rng, ctx->use_seed);

        if (ctx->writer_pref) {
            csem_wait(&ctx->read_try);
        }

        pthread_mutex_lock(&ctx->r_mtx);
        ctx->active_readers++;
        int cur_readers = ctx->active_readers;
        if (cur_readers == 1) {
            csem_wait(&ctx->rw_sem);
        }
        pthread_mutex_unlock(&ctx->r_mtx);

        if (ctx->writer_pref) {
            csem_post(&ctx->read_try);
        }

        pthread_mutex_lock(&ctx->inv_mtx);
        assert(ctx->active_writers == 0);
        if (cur_readers > ctx->max_simultaneous_readers) {
            ctx->max_simultaneous_readers = cur_readers;
        }
        long long val = ctx->shared_data;
        ctx->total_reads++;
        pthread_mutex_unlock(&ctx->inv_mtx);

        pthread_mutex_lock(&ctx->log_mtx);
        printf("[%.4f] R%d read val=%lld (active_readers=%d)\n",
               elapsed_since(&ctx->start_ts), warg->id, val, cur_readers);
        pthread_mutex_unlock(&ctx->log_mtx);

        pthread_mutex_lock(&ctx->r_mtx);
        ctx->active_readers--;
        if (ctx->active_readers == 0) {
            csem_post(&ctx->rw_sem);
        }
        pthread_mutex_unlock(&ctx->r_mtx);
    }

    return NULL;
}

static void *rw_writer_worker(void *arg) {
    RwWorkerArg *warg = (RwWorkerArg *)arg;
    RwCtx *ctx = warg->ctx;
    unsigned int rng = ctx->seed ^ (unsigned int)(warg->id * 5101 + 23);

    for (long long i = 0; i < ctx->ops_per_thread; i++) {
        random_brief_sleep(&rng, ctx->use_seed);

        struct timespec wait_start;
        clock_gettime(CLOCK_MONOTONIC, &wait_start);

        if (ctx->writer_pref) {
            pthread_mutex_lock(&ctx->w_mtx);
            ctx->waiting_writers++;
            if (ctx->waiting_writers == 1) {
                csem_wait(&ctx->read_try);
                ctx->writer_gate_closed = 1;
            }
            assert(ctx->writer_gate_closed == 1);
            pthread_mutex_unlock(&ctx->w_mtx);
        }

        csem_wait(&ctx->rw_sem);

        double waited = elapsed_since(&wait_start);

        pthread_mutex_lock(&ctx->inv_mtx);
        assert(ctx->active_readers == 0);
        assert(ctx->active_writers == 0);
        ctx->active_writers = 1;
        if (waited > ctx->longest_writer_wait_sec) {
            ctx->longest_writer_wait_sec = waited;
        }
        ctx->shared_data++;
        ctx->total_writes++;
        long long new_val = ctx->shared_data;
        pthread_mutex_unlock(&ctx->inv_mtx);

        pthread_mutex_lock(&ctx->log_mtx);
        printf("[%.4f] W%d write val=%lld\n",
               elapsed_since(&ctx->start_ts), warg->id, new_val);
        pthread_mutex_unlock(&ctx->log_mtx);

        pthread_mutex_lock(&ctx->inv_mtx);
        assert(ctx->active_writers == 1);
        ctx->active_writers = 0;
        pthread_mutex_unlock(&ctx->inv_mtx);

        csem_post(&ctx->rw_sem);

        if (ctx->writer_pref) {
            pthread_mutex_lock(&ctx->w_mtx);
            ctx->waiting_writers--;
            if (ctx->waiting_writers == 0) {
                ctx->writer_gate_closed = 0;
                csem_post(&ctx->read_try);
            }
            pthread_mutex_unlock(&ctx->w_mtx);
        }
    }

    return NULL;
}

static void *rw_trace_reader(void *arg) {
    RwTraceArg *targ = (RwTraceArg *)arg;
    RwCtx *ctx = targ->ctx;

    if (ctx->writer_pref) {
        csem_wait(&ctx->read_try);
    }

    pthread_mutex_lock(&ctx->r_mtx);
    ctx->active_readers++;
    if (ctx->active_readers == 1) {
        csem_wait(&ctx->rw_sem);
    }
    ctx->total_reads++;
    pthread_mutex_unlock(&ctx->r_mtx);

    if (ctx->writer_pref) {
        csem_post(&ctx->read_try);
    }

    rw_record_entry(ctx, targ->label);
    if (targ->hold_ms > 0) {
        struct timespec req = {0, (long)targ->hold_ms * 1000000L};
        nanosleep(&req, NULL);
    }

    pthread_mutex_lock(&ctx->r_mtx);
    ctx->active_readers--;
    if (ctx->active_readers == 0) {
        csem_post(&ctx->rw_sem);
    }
    pthread_mutex_unlock(&ctx->r_mtx);

    return NULL;
}

static void *rw_trace_writer(void *arg) {
    RwTraceArg *targ = (RwTraceArg *)arg;
    RwCtx *ctx = targ->ctx;

    if (ctx->writer_pref) {
        pthread_mutex_lock(&ctx->w_mtx);
        ctx->waiting_writers++;
        if (ctx->waiting_writers == 1) {
            csem_wait(&ctx->read_try);
        }
        pthread_mutex_unlock(&ctx->w_mtx);
    }

    csem_wait(&ctx->rw_sem);

    rw_record_entry(ctx, targ->label);
    ctx->shared_data++;
    ctx->total_writes++;

    csem_post(&ctx->rw_sem);

    if (ctx->writer_pref) {
        pthread_mutex_lock(&ctx->w_mtx);
        ctx->waiting_writers--;
        if (ctx->waiting_writers == 0) {
            csem_post(&ctx->read_try);
        }
        pthread_mutex_unlock(&ctx->w_mtx);
    }

    return NULL;
}

static int run_sync_rw(int argc, char *argv[]) {
    long long num_readers = 4;
    long long num_writers = 2;
    long long ops = 100;
    int writer_pref = 1; /* §8.4 varsayılan: writer-preference */
    int trace_order = 0;
    unsigned int seed = 0;
    int use_seed = 0;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_readers) || num_readers > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid reader count (-r must be 1..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-w") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &num_writers) || num_writers > MAX_THREADS) {
                fprintf(stderr, "Error: Invalid writer count (-w must be 1..64).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "-n") == 0) {
            if (i + 1 >= argc || !parse_ll(argv[i + 1], &ops)) {
                fprintf(stderr, "Error: Invalid operation count (-n).\n");
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--writer-pref") == 0) {
            writer_pref = 1;
        } else if (strcmp(argv[i], "--reader-pref") == 0) {
            writer_pref = 0;
        } else if (strcmp(argv[i], "--trace-order") == 0) {
            trace_order = 1;
        } else if (strcmp(argv[i], "--seed") == 0) {
            if (i + 1 >= argc || !parse_seed_u32(argv[i + 1], &seed)) {
                fprintf(stderr, "Error: Invalid seed (--seed).\n");
                return 1;
            }
            use_seed = 1;
            i++;
        } else {
            fprintf(stderr, "Error: Unknown flag '%s' for sync rw.\n", argv[i]);
            return 1;
        }
    }

    RwCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.num_readers = (int)num_readers;
    ctx.num_writers = (int)num_writers;
    ctx.ops_per_thread = ops;
    ctx.writer_pref = writer_pref;
    ctx.seed = seed;
    ctx.use_seed = use_seed;

    pthread_mutex_init(&ctx.r_mtx, NULL);
    pthread_mutex_init(&ctx.w_mtx, NULL);
    pthread_mutex_init(&ctx.inv_mtx, NULL);
    pthread_mutex_init(&ctx.log_mtx, NULL);
    csem_init(&ctx.rw_sem, 1);
    csem_init(&ctx.read_try, 1);
    clock_gettime(CLOCK_MONOTONIC, &ctx.start_ts);

    if (trace_order) {
        ctx.trace_order = 1;

        pthread_t t_r1, t_w1, t_r2;
        RwTraceArg a_r1 = {&ctx, "R1", 80};
        RwTraceArg a_w1 = {&ctx, "W1", 0};
        RwTraceArg a_r2 = {&ctx, "R2", 0};
        struct timespec step = {0, 20000000L};

        pthread_create(&t_r1, NULL, rw_trace_reader, &a_r1);
        nanosleep(&step, NULL);
        pthread_create(&t_w1, NULL, rw_trace_writer, &a_w1);
        nanosleep(&step, NULL);
        pthread_create(&t_r2, NULL, rw_trace_reader, &a_r2);

        pthread_join(t_r1, NULL);
        pthread_join(t_w1, NULL);
        pthread_join(t_r2, NULL);

        printf("Policy: %s | ControlledSequence: R1 -> W1 -> R2 | EntryOrder: %s\n",
               writer_pref ? "writer-pref" : "reader-pref", ctx.order_log);
        printf("VERIFIED\n");

        pthread_mutex_destroy(&ctx.log_mtx);
        pthread_mutex_destroy(&ctx.inv_mtx);
        pthread_mutex_destroy(&ctx.r_mtx);
        pthread_mutex_destroy(&ctx.w_mtx);
        csem_destroy(&ctx.rw_sem);
        csem_destroy(&ctx.read_try);
        return 0;
    }

    pthread_t r_threads[MAX_THREADS];
    pthread_t w_threads[MAX_THREADS];
    RwWorkerArg r_args[MAX_THREADS];
    RwWorkerArg w_args[MAX_THREADS];

    for (int i = 0; i < ctx.num_readers; i++) {
        r_args[i].id = i + 1;
        r_args[i].ctx = &ctx;
        pthread_create(&r_threads[i], NULL, rw_reader_worker, &r_args[i]);
    }
    for (int i = 0; i < ctx.num_writers; i++) {
        w_args[i].id = i + 1;
        w_args[i].ctx = &ctx;
        pthread_create(&w_threads[i], NULL, rw_writer_worker, &w_args[i]);
    }

    for (int i = 0; i < ctx.num_readers; i++) {
        pthread_join(r_threads[i], NULL);
    }
    for (int i = 0; i < ctx.num_writers; i++) {
        pthread_join(w_threads[i], NULL);
    }

    pthread_mutex_lock(&ctx.r_mtx);
    assert(ctx.active_readers == 0);
    pthread_mutex_unlock(&ctx.r_mtx);

    double elapsed = elapsed_since(&ctx.start_ts);
    long long expected_reads = num_readers * ops;
    long long expected_writes = num_writers * ops;

    assert(ctx.active_readers == 0);
    assert(ctx.active_writers == 0);
    assert(ctx.waiting_writers == 0);
    assert(ctx.total_reads == expected_reads);
    assert(ctx.total_writes == expected_writes);
    assert(ctx.shared_data == expected_writes);

    printf("Policy: %s | Readers: %d | Writers: %d | OpsPerThread: %lld\n",
           writer_pref ? "writer-pref" : "reader-pref",
           ctx.num_readers, ctx.num_writers, ctx.ops_per_thread);
    printf("Reads: %lld/%lld | Writes: %lld/%lld | FinalValue: %lld | MaxSimultaneousReaders: %d | LongestWriterWait: %.6f s | Elapsed: %.6f s\n",
           ctx.total_reads, expected_reads,
           ctx.total_writes, expected_writes,
           ctx.shared_data, ctx.max_simultaneous_readers,
           ctx.longest_writer_wait_sec, elapsed);
    printf("VERIFIED\n");

    pthread_mutex_destroy(&ctx.log_mtx);
    pthread_mutex_destroy(&ctx.inv_mtx);
    pthread_mutex_destroy(&ctx.r_mtx);
    pthread_mutex_destroy(&ctx.w_mtx);
    csem_destroy(&ctx.rw_sem);
    csem_destroy(&ctx.read_try);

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

    if (strcmp(argv[2], "pc") == 0) {
        return run_sync_pc(argc, argv);
    }

    if (strcmp(argv[2], "philo") == 0) {
        return run_sync_philo(argc, argv);
    }

    if (strcmp(argv[2], "rw") == 0) {
        return run_sync_rw(argc, argv);
    }

    fprintf(stderr, "Error: Unknown sync subcommand '%s'.\n", argv[2]);
    return 1;
}