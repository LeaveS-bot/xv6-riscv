#pragma once
#include "kernel/types.h"

typedef int pthread_t;

typedef struct { volatile int state; } pthread_mutex_t;
typedef struct { volatile int seq; } pthread_cond_t;
typedef struct { volatile int readers; volatile int writer; volatile int waiters; } pthread_rwlock_t;
typedef struct { volatile int value; } sem_t;

int pthread_create(pthread_t *thread, const void *attr,
                   void *(*start_routine)(void*), void *arg);
int pthread_join(pthread_t thread, void **retval);
void pthread_exit(void *retval) __attribute__((noreturn));
pthread_t pthread_self(void);

int pthread_mutex_init(pthread_mutex_t *m, const void *attr);
int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_trylock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);
int pthread_mutex_destroy(pthread_mutex_t *m);

int pthread_cond_init(pthread_cond_t *c, const void *attr);
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *ts);
int pthread_cond_signal(pthread_cond_t *c);
int pthread_cond_broadcast(pthread_cond_t *c);
int pthread_cond_destroy(pthread_cond_t *c);

int pthread_rwlock_init(pthread_rwlock_t *rw, const void *attr);
int pthread_rwlock_rdlock(pthread_rwlock_t *rw);
int pthread_rwlock_wrlock(pthread_rwlock_t *rw);
int pthread_rwlock_unlock(pthread_rwlock_t *rw);
int pthread_rwlock_destroy(pthread_rwlock_t *rw);

int sem_init(sem_t *s, int pshared, unsigned int value);
int sem_wait(sem_t *s);
int sem_post(sem_t *s);
int sem_destroy(sem_t *s);
