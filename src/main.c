#include "sched/sched.h"
#include "sync/sync.h"
#include "variant.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int parse_positive_int(const char *str, int *out, int allow_zero) {
    char *endptr = NULL;
    long val = strtol(str, &endptr, 10);
    if (str[0] == '\0' || *endptr != '\0') return 0;
    if (allow_zero ? (val < 0) : (val <= 0)) return 0;
    *out = (int)val;
    return 1;
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Error: Not enough arguments provided.\n");
        return 1;
    }

    if(strcmp(argv[1], "sched") == 0) {
        const char *policy = NULL;
        const char *filepath = NULL;
        int quantum = 4;
        int switch_cost = 0;
        int aging = 0;
        int trace = 0;
        int csv = 0;
        int compare = 0;

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-a") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "Error: Missing policy after -a.\n");
                    return 1;
                }
                policy = argv[++i];
            } else if (strcmp(argv[i], "-q") == 0) {
                if (i + 1 >= argc || !parse_positive_int(argv[i+1], &quantum, 0)) {
                    fprintf(stderr, "Error: Invalid quantum value.\n");
                    return 1;
                }
                i++;
            } else if (strcmp(argv[i], "-c") == 0) {
                if (i + 1 >= argc || !parse_positive_int(argv[i + 1], &switch_cost, 1)) {
                    fprintf(stderr, "Error: Invalid context switch cost.\n");
                    return 1;
                }
                i++;
            } else if (strcmp(argv[i], "--aging") == 0) {
                if (i+1 >= argc || !parse_positive_int(argv[i+1], &aging, 0)) {
                    fprintf(stderr, "Error: Invalid aging interval.\n");
                    return 1;
                }
                i++;
            } else if (strcmp(argv[i], "--trace") == 0) {
                trace = 1;
            } else if (strcmp(argv[i],"--csv") == 0){
                csv = 1;
            } else if (strcmp(argv[i],"--compare") == 0){
                compare = 1;
            } else if (argv[i][0] == '-'){
                fprintf(stderr, "Error: Unknown flag %s\n", argv[i]);
                return 1; 
            } else {
                if (filepath != NULL) {
                    fprintf(stderr, "Error: Unexpected extra argument '%s'.\n",argv[i]);
                    return 1;
                }
                filepath = argv[i];
            }
        }

        if (filepath == NULL) {
            fprintf(stderr, "Error: Missing input file.\n");
            return 1;
        }

        if (!compare && policy == NULL) {
            fprintf(stderr, "Error: Missing scheduling policy (-a).\n");
            return 1;
        }

        if (policy != NULL && 
            (strcmp(policy, "hrrn") == 0 || strcmp(policy,"lottery") == 0 || strcmp(policy, "mlfq") == 0)) {
            fprintf(stderr, "Not implemented policy\n");
            return 1;
        }

        Process procs[MAX_PROCS];
        int count = 0;
        if (load_processes(filepath, procs, &count) != 0){
            return 1;
        }
        
        if (compare) {
            return run_compare(procs, count, quantum, switch_cost, aging);
        }
        return run_scheduler(procs, count, policy, quantum, switch_cost, aging, trace, csv);
    }

    if(strcmp(argv[1], "variant") == 0) {
        return run_variant(argc, argv);
    }

    if (strcmp(argv[1], "sync") == 0) {
        return run_sync(argc, argv);
    }

    fprintf(stderr, "Error: Invalid command or arguments.\n");
    return 1;
}