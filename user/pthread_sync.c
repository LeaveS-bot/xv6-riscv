#include "kernel/types.h"
#include "user/user.h"
#include "pthread.h"

int pthread_mutex_init(pthread_mutex_t *m, const void *attr)
{
  (void)attr; m->state = 0; return 0;
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
  while (__sync_lock_test_and_set(&m->state, 1) != 0) { /* spin */ }
  return 0;
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
  return (__sync_lock_test_and_set(&m->state, 1) == 0) ? 0 : -1;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
  __sync_lock_release(&m->state);
  return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{ (void)m; return 0; }

int pthread_cond_init(pthread_cond_t *c, const void *attr)
{ (void)attr; c->seq = 0; return 0; }

int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{ (void)c; (void)m; return 0; }

int pthread_cond_signal(pthread_cond_t *c)
{ __sync_add_and_fetch(&c->seq, 1); return 0; }

int pthread_cond_broadcast(pthread_cond_t *c)
{ __sync_add_and_fetch(&c->seq, 1); return 0; }

int pthread_cond_destroy(pthread_cond_t *c)
{ (void)c; return 0; }
