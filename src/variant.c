#include "variant.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t x;

void gen_seed(uint32_t seed) {
    x = seed & 0x7fffffffu;
}

uint32_t gen_next(uint32_t k) {
    x = (x * 1103515245u + 12345u) & 0x7fffffffu;
    return (x >> 16) % k;
}

int run_variant(int argc, char *argv[]) {
    if(argc < 3 || argc > 4) {
        fprintf(stderr, "Error: Usage: ./minios variant <student_no> [--workload|--refs]\n");
        return 1;
    }

    char *endptr=NULL;
    unsigned long raw_n = strtoul(argv[2], &endptr,10);
    if(argv[2][0] == '\0' || *endptr != '\0') {
        fprintf(stderr, "Error: Invalid student number '%s'.\n",argv[2]);
        return 1;
    }

    uint32_t n = (uint32_t)raw_n;
    uint32_t v = n % 36u;

    if(argc == 3) {
        const char *sched_names[] = {"hrrn", "lottery", "mlfq"};
        const char *sync_names[] = {"rw", "barber", "smokers"};
        const char *alloc_names[] = {"next", "buddy"};
        const char *page_names[] = {"clock", "lfu"};

        printf("v = %u -> %s, %s, %s, %s\n",
                v,
                sched_names[v % 3u],
                sync_names[(v / 3u) % 3u],
                alloc_names[(v / 9u) % 2u],
                page_names[(v / 18u) % 2u]);
        return 0;
    }

    if (strcmp(argv[3], "--workload") == 0) {
        gen_seed(n);
        uint32_t arrival = 0;
        for (int i = 1; i <= 8; i++) {
            arrival += gen_next(4);
            uint32_t prio = gen_next(5);
            uint32_t count = 1u + 2u * gen_next(3);
            printf("P%d %u %u", i, arrival, prio);
            for (uint32_t b = 0; b < count; b++) {
                printf(" %u", 1u + gen_next(8));
            }
            printf("\n");
        }
        return 0;
    }

    if(strcmp(argv[3], "--refs") == 0) {
        gen_seed(n);
        for (int i = 0; i < 30; i++) {
            printf("%u%s", gen_next(8), (i == 29) ? "\n" : " ");
        }
        return 0;
    }

    fprintf(stderr, "Error: Unknown variant flag '%s'.\n", argv[3]);
    return 1;
}