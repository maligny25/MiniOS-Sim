#include "csem.h"

int csem_init(csem_t *sem, int initial_value) {
    if (!sem || initial_value < 0) return -1;
    sem->count = initial_value;
    if (pthread_mutex_init(&sem->mtx, NULL) != 0) return -1;
    if (pthread_cond_init(&sem->cond, NULL) != 0) {
        pthread_mutex_destroy(&sem->mtx);
        return -1;
    }
    return 0;
}

void csem_wait(csem_t *sem) {
    pthread_mutex_lock(&sem->mtx);
    while (sem->count == 0) {
        pthread_cond_wait(&sem->cond, &sem->mtx);
    }
    sem->count--;
    pthread_mutex_unlock(&sem->mtx);
}

void csem_post(csem_t *sem) {
    pthread_mutex_lock(&sem->mtx);
    sem->count++;
    pthread_cond_signal(&sem->cond);
    pthread_mutex_unlock(&sem->mtx);
}

void csem_destroy(csem_t *sem) {
    pthread_cond_destroy(&sem->cond);
    pthread_mutex_destroy(&sem->mtx);
}