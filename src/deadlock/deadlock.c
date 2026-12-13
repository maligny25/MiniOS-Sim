#include "deadlock.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PROCS 64
#define MAX_RES 32
#define MAX_REQS 256

typedef struct {
    int pid;
    int req[MAX_RES];
} BankRequest;

typedef struct {
    int num_procs;
    int num_res;

    int has_total;
    int total[MAX_RES];

    int has_avail;
    int available[MAX_RES];

    int allocation[MAX_PROCS][MAX_RES];
    int max_or_req[MAX_PROCS][MAX_RES];
    int need[MAX_PROCS][MAX_RES];

    int num_reqs;
    BankRequest requests[MAX_REQS];
} DeadlockState;

static int read_next_token(FILE *fp, char *buf, size_t buf_sz) {
    int c;
    while ((c = fgetc(fp)) != EOF) {
        if (c == '#') {
            while ((c = fgetc(fp)) != EOF && c != '\n') {
            }
            continue;
        }
        if (!isspace((unsigned char)c)) {
            size_t len = 0;
            buf[len++] = (char)c;
            while ((c = fgetc(fp)) != EOF && !isspace((unsigned char)c) && c != '#') {
                if (len + 1 < buf_sz) {
                    buf[len++] = (char)c;
                }
            }
            if (c == '#') {
                while ((c = fgetc(fp)) != EOF && c != '\n') {
                }
            }
            buf[len] = '\0';
            return 1;
        }
    }
    return 0;
}

static int parse_nonneg_int(const char *tok, int *out) {
    char *endptr = NULL;
    long val = strtol(tok, &endptr, 10);
    if (tok[0] == '\0' || *endptr != '\0' || val < 0 || val > 1000000) {
        return 0;
    }
    *out = (int)val;
    return 1;
}

static int read_next_int(FILE *fp, int *out) {
    char tok[64];
    if (!read_next_token(fp, tok, sizeof(tok))) {
        return 0;
    }
    return parse_nonneg_int(tok, out);
}

static int parse_proc_id(const char *tok, int num_procs, int *out_pid) {
    const char *num_part = tok;
    if (tok[0] == 'T' || tok[0] == 't' || tok[0] == 'P' || tok[0] == 'p') {
        num_part = tok + 1;
    }
    int pid = -1;
    if (!parse_nonneg_int(num_part, &pid) || pid < 0 || pid >= num_procs) {
        return 0;
    }
    *out_pid = pid;
    return 1;
}

static int parse_deadlock_file(const char *path, DeadlockState *st, int is_bank) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "Error: Cannot open input file '%s'.\n", path);
        return 0;
    }

    memset(st, 0, sizeof(*st));
    int got_p = 0, got_r = 0, got_alloc = 0, got_matrix2 = 0;
    char tok[64];

    while (read_next_token(fp, tok, sizeof(tok))) {
        if (strcmp(tok, "P") == 0) {
            if (!read_next_int(fp, &st->num_procs) || st->num_procs < 1 || st->num_procs > MAX_PROCS) {
                fprintf(stderr, "Error: Invalid process count P in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            got_p = 1;
        } else if (strcmp(tok, "R") == 0) {
            if (!read_next_int(fp, &st->num_res) || st->num_res < 1 || st->num_res > MAX_RES) {
                fprintf(stderr, "Error: Invalid resource count R in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            got_r = 1;
        } else if (strcmp(tok, "TOTAL") == 0) {
            if (!got_r) {
                fprintf(stderr, "Error: TOTAL appeared before R in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            for (int j = 0; j < st->num_res; j++) {
                if (!read_next_int(fp, &st->total[j])) {
                    fprintf(stderr, "Error: Incomplete TOTAL vector in '%s'.\n", path);
                    fclose(fp);
                    return 0;
                }
            }
            st->has_total = 1;
        } else if (strcmp(tok, "AVAILABLE") == 0) {
            if (!got_r) {
                fprintf(stderr, "Error: AVAILABLE appeared before R in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            for (int j = 0; j < st->num_res; j++) {
                if (!read_next_int(fp, &st->available[j])) {
                    fprintf(stderr, "Error: Incomplete AVAILABLE vector in '%s'.\n", path);
                    fclose(fp);
                    return 0;
                }
            }
            st->has_avail = 1;
        } else if (strcmp(tok, "ALLOCATION") == 0) {
            if (!got_p || !got_r) {
                fprintf(stderr, "Error: ALLOCATION appeared before P/R in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            for (int i = 0; i < st->num_procs; i++) {
                for (int j = 0; j < st->num_res; j++) {
                    if (!read_next_int(fp, &st->allocation[i][j])) {
                        fprintf(stderr, "Error: Incomplete ALLOCATION matrix in '%s'.\n", path);
                        fclose(fp);
                        return 0;
                    }
                }
            }
            got_alloc = 1;
        } else if (strcmp(tok, "MAX") == 0 || strcmp(tok, "REQUEST") == 0) {
            if (!got_p || !got_r) {
                fprintf(stderr, "Error: %s appeared before P/R in '%s'.\n", tok, path);
                fclose(fp);
                return 0;
            }
            for (int i = 0; i < st->num_procs; i++) {
                for (int j = 0; j < st->num_res; j++) {
                    if (!read_next_int(fp, &st->max_or_req[i][j])) {
                        fprintf(stderr, "Error: Incomplete %s matrix in '%s'.\n", tok, path);
                        fclose(fp);
                        return 0;
                    }
                }
            }
            got_matrix2 = 1;
        } else if (strcmp(tok, "REQ") == 0) {
            if (!is_bank || !got_p || !got_r) {
                fprintf(stderr, "Error: Unexpected REQ in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            if (st->num_reqs >= MAX_REQS) {
                fprintf(stderr, "Error: Too many REQ entries in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            char pid_tok[64];
            int pid = -1;
            if (!read_next_token(fp, pid_tok, sizeof(pid_tok)) ||
                !parse_proc_id(pid_tok, st->num_procs, &pid)) {
                fprintf(stderr, "Error: Invalid process ID in REQ in '%s'.\n", path);
                fclose(fp);
                return 0;
            }
            st->requests[st->num_reqs].pid = pid;
            for (int j = 0; j < st->num_res; j++) {
                if (!read_next_int(fp, &st->requests[st->num_reqs].req[j])) {
                    fprintf(stderr, "Error: Incomplete REQ vector in '%s'.\n", path);
                    fclose(fp);
                    return 0;
                }
            }
            st->num_reqs++;
        } else {
            fprintf(stderr, "Error: Unexpected token '%s' in '%s'.\n", tok, path);
            fclose(fp);
            return 0;
        }
    }

    fclose(fp);

    if (!got_p || !got_r || !got_alloc || !got_matrix2) {
        fprintf(stderr, "Error: Missing required section in '%s'.\n", path);
        return 0;
    }

    if (is_bank) {
        if (!st->has_total && !st->has_avail) {
            fprintf(stderr, "Error: Missing TOTAL or AVAILABLE in '%s'.\n", path);
            return 0;
        }
        if (st->has_total) {
            for (int j = 0; j < st->num_res; j++) {
                int allocated_sum = 0;
                for (int i = 0; i < st->num_procs; i++) {
                    allocated_sum += st->allocation[i][j];
                }
                if (allocated_sum > st->total[j]) {
                    fprintf(stderr, "Error: Total allocated exceeds TOTAL for resource %d.\n", j);
                    return 0;
                }
                st->available[j] = st->total[j] - allocated_sum;
            }
        }
    } else {
        if (!st->has_avail) {
            fprintf(stderr, "Error: Missing AVAILABLE in '%s'.\n", path);
            return 0;
        }
    }

    return 1;
}

static int banker_is_safe(const DeadlockState *st, int safe_seq[]) {
    int work[MAX_RES];
    int finish[MAX_PROCS];

    for (int j = 0; j < st->num_res; j++) {
        work[j] = st->available[j];
    }
    memset(finish, 0, sizeof(finish));

    int count = 0;
    while (count < st->num_procs) {
        int found = 0;
        for (int i = 0; i < st->num_procs; i++) {
            if (!finish[i]) {
                int can_run = 1;
                for (int j = 0; j < st->num_res; j++) {
                    if (st->need[i][j] > work[j]) {
                        can_run = 0;
                        break;
                    }
                }
                if (can_run) {
                    for (int j = 0; j < st->num_res; j++) {
                        work[j] += st->allocation[i][j];
                    }
                    finish[i] = 1;
                    if (safe_seq) {
                        safe_seq[count] = i;
                    }
                    count++;
                    found = 1;
                    break;
                }
            }
        }
        if (!found) {
            break;
        }
    }

    return (count == st->num_procs) ? 1 : 0;
}

static int run_deadlock_bank(const char *input_path) {
    DeadlockState st;
    if (!parse_deadlock_file(input_path, &st, 1)) {
        return 1;
    }

    for (int i = 0; i < st.num_procs; i++) {
        for (int j = 0; j < st.num_res; j++) {
            if (st.allocation[i][j] > st.max_or_req[i][j]) {
                fprintf(stderr, "Error: Allocation exceeds Max for T%d resource %d.\n", i, j);
                return 1;
            }
            st.need[i][j] = st.max_or_req[i][j] - st.allocation[i][j];
        }
    }

    printf("Available:");
    for (int j = 0; j < st.num_res; j++) {
        printf(" %d", st.available[j]);
    }
    printf("\n");

    printf("Need:\n");
    for (int i = 0; i < st.num_procs; i++) {
        printf("T%d:", i);
        for (int j = 0; j < st.num_res; j++) {
            printf(" %d", st.need[i][j]);
        }
        printf("\n");
    }

    int safe_seq[MAX_PROCS];
    if (banker_is_safe(&st, safe_seq)) {
        printf("Safe sequence:");
        for (int i = 0; i < st.num_procs; i++) {
            printf(" T%d", safe_seq[i]);
        }
        printf("\n");
    } else {
        printf("UNSAFE\n");
    }

    for (int r = 0; r < st.num_reqs; r++) {
        int p = st.requests[r].pid;
        printf("REQ T%d", p);
        for (int j = 0; j < st.num_res; j++) {
            printf(" %d", st.requests[r].req[j]);
        }
        printf(" -> ");

        int exceeds_need = 0;
        for (int j = 0; j < st.num_res; j++) {
            if (st.requests[r].req[j] > st.need[p][j]) {
                exceeds_need = 1;
                break;
            }
        }
        if (exceeds_need) {
            printf("DENIED: exceeds need\n");
            continue;
        }

        int not_avail = 0;
        for (int j = 0; j < st.num_res; j++) {
            if (st.requests[r].req[j] > st.available[j]) {
                not_avail = 1;
                break;
            }
        }
        if (not_avail) {
            printf("WAIT: resources not available\n");
            continue;
        }

        for (int j = 0; j < st.num_res; j++) {
            st.available[j] -= st.requests[r].req[j];
            st.allocation[p][j] += st.requests[r].req[j];
            st.need[p][j] -= st.requests[r].req[j];
        }

        if (banker_is_safe(&st, NULL)) {
            printf("GRANTED\n");
        } else {
            for (int j = 0; j < st.num_res; j++) {
                st.available[j] += st.requests[r].req[j];
                st.allocation[p][j] -= st.requests[r].req[j];
                st.need[p][j] += st.requests[r].req[j];
            }
            printf("DENIED: unsafe state\n");
        }
    }

    if (st.num_reqs > 0) {
        int post_seq[MAX_PROCS];
        if (banker_is_safe(&st, post_seq)) {
            printf("Safe sequence after requests:");
            for (int i = 0; i < st.num_procs; i++) {
                printf(" T%d", post_seq[i]);
            }
            printf("\n");
        } else {
            printf("UNSAFE after requests\n");
        }
    }

    return 0;
}

static int detect_deadlocked_procs(const DeadlockState *st, const int terminated[], int deadlocked[]) {
    int work[MAX_RES];
    int finish[MAX_PROCS];

    for (int j = 0; j < st->num_res; j++) {
        work[j] = st->available[j];
    }

    for (int i = 0; i < st->num_procs; i++) {
        if (terminated[i]) {
            finish[i] = 1;
            continue;
        }
        int holds_any = 0;
        for (int j = 0; j < st->num_res; j++) {
            if (st->allocation[i][j] > 0) {
                holds_any = 1;
                break;
            }
        }
        finish[i] = holds_any ? 0 : 1;
    }

    while (1) {
        int found = 0;
        for (int i = 0; i < st->num_procs; i++) {
            if (!finish[i]) {
                int can_satisfy = 1;
                for (int j = 0; j < st->num_res; j++) {
                    if (st->max_or_req[i][j] > work[j]) {
                        can_satisfy = 0;
                        break;
                    }
                }
                if (can_satisfy) {
                    for (int j = 0; j < st->num_res; j++) {
                        work[j] += st->allocation[i][j];
                    }
                    finish[i] = 1;
                    found = 1;
                }
            }
        }
        if (!found) {
            break;
        }
    }

    int count = 0;
    for (int i = 0; i < st->num_procs; i++) {
        deadlocked[i] = (!terminated[i] && !finish[i]) ? 1 : 0;
        if (deadlocked[i]) {
            count++;
        }
    }
    return count;
}

static int run_deadlock_detect(const char *input_path) {
    DeadlockState st;
    if (!parse_deadlock_file(input_path, &st, 0)) {
        return 1;
    }

    int terminated[MAX_PROCS];
    int deadlocked[MAX_PROCS];
    memset(terminated, 0, sizeof(terminated));

    int dl_count = detect_deadlocked_procs(&st, terminated, deadlocked);
    if (dl_count == 0) {
        printf("NO DEADLOCK\n");
        return 0;
    }

    int step = 1;
    while (dl_count > 0) {
        printf("Step %d - Deadlocked:", step);
        for (int i = 0; i < st.num_procs; i++) {
            if (deadlocked[i]) {
                printf(" T%d", i);
            }
        }
        printf("\n");

        int victim = -1;
        int min_units = 0;
        for (int i = 0; i < st.num_procs; i++) {
            if (deadlocked[i]) {
                int units = 0;
                for (int j = 0; j < st.num_res; j++) {
                    units += st.allocation[i][j];
                }
                if (victim == -1 || units < min_units || (units == min_units && i > victim)) {
                    victim = i;
                    min_units = units;
                }
            }
        }

        printf("Step %d - Victim: T%d (held %d units) -> released:", step, victim, min_units);
        for (int j = 0; j < st.num_res; j++) {
            printf(" %d", st.allocation[victim][j]);
            st.available[j] += st.allocation[victim][j];
            st.allocation[victim][j] = 0;
            st.max_or_req[victim][j] = 0;
        }
        printf("\n");

        terminated[victim] = 1;
        step++;
        dl_count = detect_deadlocked_procs(&st, terminated, deadlocked);
    }

    printf("NO DEADLOCK\n");
    return 0;
}

int run_deadlock(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Error: Usage: ./minios deadlock <bank|detect> FILE\n");
        return 1;
    }

    const char *input_path = argv[3];

    if (strcmp(argv[2], "bank") == 0) {
        return run_deadlock_bank(input_path);
    }

    if (strcmp(argv[2], "detect") == 0) {
        return run_deadlock_detect(input_path);
    }

    fprintf(stderr, "Error: Unknown deadlock subcommand '%s'.\n", argv[2]);
    return 1;
}