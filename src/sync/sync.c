#define _POSIX_C_SOURCE 200809L
#include "csem.h"
#include "sync.h"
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

    long long total_items;
    long long next_produce_id;
    long long produced_count;
    long long consumed_count;
    long long produced_sum;
    long long consumed_sum;

    pthread_mutex_t buf_mtx;
    pthread_mutex_t state_mtx;
    csem_t empty_slots;
    csem_t filled_slots;
} PcCtx;

typedef struct {
    long long iterations;
    int unsafe;
    long long counter;
    pthread_mutex_t mtx;
} RaceCtx;

typedef struct {
    int num_philos;
    long long meals_per_philo;
    int deadlock_mode;

    pthread_mutex_t *forks;
    pthread_mutex_t state_mtx;
    pthread_cond_t all_ready_cond;

    int ready_count;
    long long total_meals_eaten;
    int *meals_by_philo;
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

    long long shared_data;
    long long total_reads;
    long long total_writes;

    int active_readers;
    int waiting_writers;

    pthread_mutex_t r_mtx;
    pthread_mutex_t w_mtx;
    csem_t rw_sem;
    csem_t read_try;

    int trace_order;
    int hold_ms;
    pthread_mutex_t log_mtx;
    char order_log[64];
    int order_len;
} RwCtx;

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

static void *pc_producer(void *arg) {
    PcCtx *ctx = (PcCtx *)arg;
    while (1) {
        pthread_mutex_lock(&ctx->state_mtx);
        if (ctx->next_produce_id > ctx->total_items) {
            pthread_mutex_unlock(&ctx->state_mtx);
            break;
        }
        long long item = ctx->next_produce_id++;
        pthread_mutex_unlock(&ctx->state_mtx);

        csem_wait(&ctx->empty_slots);

        pthread_mutex_lock(&ctx->buf_mtx);
        ctx->buffer[ctx->tail] = (int)item;
        ctx->tail = (ctx->tail + 1) % ctx->capacity;
        ctx->produced_count++;
        ctx->produced_sum += item;
        pthread_mutex_unlock(&ctx->buf_mtx);

        csem_post(&ctx->filled_slots);
    }
    return NULL;
}

static void *pc_consumer(void *arg) {
    PcCtx *ctx = (PcCtx *)arg;
    while (1) {
        csem_wait(&ctx->filled_slots);

        pthread_mutex_lock(&ctx->buf_mtx);
        if (ctx->consumed_count >= ctx->total_items) {
            pthread_mutex_unlock(&ctx->buf_mtx);
            csem_post(&ctx->filled_slots);
            break;
        }
        int item = ctx->buffer[ctx->head];
        ctx->head = (ctx->head + 1) % ctx->capacity;
        ctx->consumed_count++;
        ctx->consumed_sum += item;
        pthread_mutex_unlock(&ctx->buf_mtx);

        csem_post(&ctx->empty_slots);
    }
    return NULL;
}

static int run_sync_pc(int argc, char *argv[]) {
    long long num_prod = 2;
    long long num_cons = 2;
    long long buf_cap = 8;
    long long total_items = 1000;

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
    ctx.buffer = malloc(sizeof(int) * (size_t)ctx.capacity);
    if (!ctx.buffer) {
        fprintf(stderr, "Error: Out of memory.\n");
        return 1;
    }

    pthread_mutex_init(&ctx.buf_mtx, NULL);
    pthread_mutex_init(&ctx.state_mtx, NULL);
    csem_init(&ctx.empty_slots, ctx.capacity);
    csem_init(&ctx.filled_slots, 0);

    pthread_t prods[MAX_THREADS];
    pthread_t cons[MAX_THREADS];

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (long long p = 0; p < num_prod; p++) {
        pthread_create(&prods[p], NULL, pc_producer, &ctx);
    }
    for (long long c = 0; c < num_cons; c++) {
        pthread_create(&cons[c], NULL, pc_consumer, &ctx);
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

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = (double)(end.tv_sec - start.tv_sec) +
                     (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    long long expected_sum = total_items * (total_items + 1) / 2;

    printf("Producers: %lld | Consumers: %lld | Buffer: %lld | Items: %lld\n",
           num_prod, num_cons, buf_cap, total_items);
    printf("Produced: %lld (sum=%lld) | Consumed: %lld (sum=%lld) | ExpectedSum: %lld | Elapsed: %.6f s\n",
           ctx.produced_count, ctx.produced_sum, ctx.consumed_count, ctx.consumed_sum, expected_sum, elapsed);

    csem_destroy(&ctx.empty_slots);
    csem_destroy(&ctx.filled_slots);
    pthread_mutex_destroy(&ctx.buf_mtx);
    pthread_mutex_destroy(&ctx.state_mtx);
    free(ctx.buffer);

    return (ctx.produced_count == total_items &&
            ctx.consumed_count == total_items &&
            ctx.consumed_sum == expected_sum) ? 0 : 1;
}

static void *philo_worker(void *arg) {
    PhiloArg *parg = (PhiloArg *)arg;
    int id = parg->id;
    PhiloCtx *ctx = parg->ctx;

    int left = id;
    int right = (id + 1) % ctx->num_philos;

    if (ctx->deadlock_mode) {
        pthread_mutex_lock(&ctx->forks[left]);

        pthread_mutex_lock(&ctx->state_mtx);
        ctx->ready_count++;
        if (ctx->ready_count == ctx->num_philos) {
            pthread_cond_broadcast(&ctx->all_ready_cond);
        } else {
            while (ctx->ready_count < ctx->num_philos) {
                pthread_cond_wait(&ctx->all_ready_cond, &ctx->state_mtx);
            }
        }
        pthread_mutex_unlock(&ctx->state_mtx);

        pthread_mutex_lock(&ctx->forks[right]);

        pthread_mutex_unlock(&ctx->forks[right]);
        pthread_mutex_unlock(&ctx->forks[left]);
        
        return NULL;
    }

    int first = (left < right) ? left : right;
    int second = (left < right) ? right : left;

    for (long long m = 0; m < ctx->meals_per_philo; m++) {
        pthread_mutex_lock(&ctx->forks[first]);
        pthread_mutex_lock(&ctx->forks[second]);

        ctx->meals_by_philo[id]++;
        pthread_mutex_lock(&ctx->state_mtx);
        ctx->total_meals_eaten++;
        pthread_mutex_unlock(&ctx->state_mtx);

        pthread_mutex_unlock(&ctx->forks[second]);
        pthread_mutex_unlock(&ctx->forks[first]);
    }

    return NULL;
}

static int run_sync_philo(int argc, char *argv[]) {
    long long num_philos = 5;
    long long meals = 100;
    int deadlock_mode = 0;

    for (int i =3; i < argc; i++) {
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
        } else if (strcmp(argv[i], "--deadlock") == 0) {
            deadlock_mode = 1;
        } else {
            fprintf(stderr, "Error: Unknown flag '%s' for sync philo.\n", argv[i]);
            return 1;
        }
    }

    PhiloCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.num_philos = (int)num_philos;
    ctx.meals_per_philo = meals;
    ctx.deadlock_mode = deadlock_mode;

    ctx.forks = malloc(sizeof(pthread_mutex_t) * (size_t)ctx.num_philos);
    ctx.meals_by_philo = calloc((size_t)ctx.num_philos, sizeof(int));
    if (!ctx.forks || !ctx.meals_by_philo) {
        fprintf(stderr, "Error: Out of memory.\n");
        free(ctx.forks);
        free(ctx.meals_by_philo);
        return 1;
    }

    pthread_mutex_init(&ctx.state_mtx, NULL);
    pthread_cond_init(&ctx.all_ready_cond, NULL);
    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_mutex_init(&ctx.forks[i], NULL);
    }

    pthread_t threads[MAX_THREADS];
    PhiloArg args[MAX_THREADS];

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < ctx.num_philos; i++) {
        args[i].id = i;
        args[i].ctx = &ctx;
        pthread_create(&threads[i], NULL, philo_worker, &args[i]);
    }

    if (deadlock_mode) {
        struct timespec req = {0, 150000000L};
        nanosleep(&req, NULL);

        pthread_mutex_lock(&ctx.state_mtx);
        int held = ctx.ready_count;
        long long eaten = ctx.total_meals_eaten;
        pthread_mutex_unlock(&ctx.state_mtx);

        printf("Mode: deadlock | Philosophers: %d | TargetMeals: %lld\n",
               ctx.num_philos, ctx.meals_per_philo);
        printf("Status: Deadlock detected (%d/%d philosophers holding left fork, total meals=%lld)\n",
               held, ctx.num_philos, eaten);
        fflush(stdout);
        _exit(0);
    }

    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_join(threads[i], NULL);
    }

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = (double)(end.tv_sec - start.tv_sec) +
                     (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    long long expected_meals = num_philos * meals;

    int all_philos_complete = 1;
        for (int i = 0; i < ctx.num_philos; i++) {
            if (ctx.meals_by_philo[i] != ctx.meals_per_philo) {
                all_philos_complete = 0;
                break;
            }
        }

    printf("Mode: ordered | Philosophers: %d | MealsPerPhilo: %lld\n",
           ctx.num_philos, ctx.meals_per_philo);
    printf("ExpectedMeals: %lld | ActualMeals: %lld | AllPhilosComplete: %s | Elapsed: %.6f s\n",
           expected_meals, ctx.total_meals_eaten,
           all_philos_complete ? "yes" : "no", elapsed);

    for (int i = 0; i < ctx.num_philos; i++) {
        pthread_mutex_destroy(&ctx.forks[i]);
    }
    pthread_cond_destroy(&ctx.all_ready_cond);
    pthread_mutex_destroy(&ctx.state_mtx);
    free(ctx.forks);
    free(ctx.meals_by_philo);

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
    RwCtx *ctx = (RwCtx *)arg;

    for (long long i = 0; i < ctx->ops_per_thread; i++) {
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

        volatile long long snapshot = ctx->shared_data;
        (void)snapshot;

        if (ctx->trace_order && ctx->hold_ms > 0) {
          struct timespec req = {0, (long)ctx->hold_ms * 1000000L};
          nanosleep(&req, NULL);
        }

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
    RwCtx *ctx = (RwCtx *)arg;

    for (long long i = 0; i < ctx->ops_per_thread; i++) {
        if (ctx->writer_pref) {
            pthread_mutex_lock(&ctx->w_mtx);
            ctx->waiting_writers++;
            if (ctx->waiting_writers == 1) {
                csem_wait(&ctx->read_try);
            }
            pthread_mutex_unlock(&ctx->w_mtx);
        }

        csem_wait(&ctx->rw_sem);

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
    long long ops = 1000;
    int writer_pref = 0;
    int trace_order = 0;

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
        } else if (strcmp(argv[i], "--trace-order") == 0) {
            trace_order = 1;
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

    pthread_mutex_init(&ctx.r_mtx, NULL);
    pthread_mutex_init(&ctx.w_mtx, NULL);
    csem_init(&ctx.rw_sem, 1);
    csem_init(&ctx.read_try, 1);

    if (trace_order) {
     ctx.trace_order = 1;
     pthread_mutex_init(&ctx.log_mtx, NULL);

     pthread_t t_r1, t_w1, t_r2;
     RwTraceArg a_r1 = {&ctx, "R1", 80};
     RwTraceArg a_w1 = {&ctx, "W1", 0};
     RwTraceArg a_r2 = {&ctx, "R2", 0};
     struct timespec step = {0, 20000000L}; /* 20 ms arayla kontrollü giriş */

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

     pthread_mutex_destroy(&ctx.log_mtx);
     pthread_mutex_destroy(&ctx.r_mtx);
     pthread_mutex_destroy(&ctx.w_mtx);
     csem_destroy(&ctx.rw_sem);
     csem_destroy(&ctx.read_try);
     return 0;
    }

    pthread_t r_threads[MAX_THREADS];
    pthread_t w_threads[MAX_THREADS];

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (int i = 0; i < ctx.num_readers; i++) {
        pthread_create(&r_threads[i], NULL, rw_reader_worker, &ctx);
    }
    for (int i = 0; i < ctx.num_writers; i++) {
        pthread_create(&w_threads[i], NULL, rw_writer_worker, &ctx);
    }

    for (int i = 0; i < ctx.num_readers; i++) {
        pthread_join(r_threads[i], NULL);
    }
    for (int i = 0; i < ctx.num_writers; i++) {
        pthread_join(w_threads[i], NULL);
    }

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = (double)(end.tv_sec - start.tv_sec) +
                     (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    long long expected_reads = num_readers * ops;
    long long expected_writes = num_writers * ops;

    printf("Policy: %s | Readers: %d | Writers: %d | OpsPerThread: %lld\n",
           writer_pref ? "writer-pref" : "reader-pref",
           ctx.num_readers, ctx.num_writers, ctx.ops_per_thread);
    printf("Reads: %lld/%lld | Writes: %lld/%lld | FinalValue: %lld | Elapsed: %.6f s\n",
           ctx.total_reads, expected_reads,
           ctx.total_writes, expected_writes,
           ctx.shared_data, elapsed);

    pthread_mutex_destroy(&ctx.r_mtx);
    pthread_mutex_destroy(&ctx.w_mtx);
    csem_destroy(&ctx.rw_sem);
    csem_destroy(&ctx.read_try);

    return (ctx.total_reads == expected_reads &&
            ctx.total_writes == expected_writes &&
            ctx.shared_data == expected_writes) ? 0 : 1;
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