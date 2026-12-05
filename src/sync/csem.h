#ifndef CSEM_H
#define CSEM_H

#include <pthread.h>

typedef struct {
    int count;
    pthread_mutex_t mtx;
    pthread_cond_t cond;
} csem_t;

int csem_init(csem_t *sem, int initial_value);
void csem_wait(csem_t *sem);
void csem_post(csem_t *sem);
void csem_destroy(csem_t *sem);

#endif