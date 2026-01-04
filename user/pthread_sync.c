#include "kernel/types.h"
#include "user/user.h"
#include "futex.h"
#include "pthread.h"

// 互斥锁状态：0=未锁，1=已锁(无等待者)，2=已锁(有等待者)
int pthread_mutex_init(pthread_mutex_t *m, const void *attr)
{
  (void)attr; m->state = 0; return 0;
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
  // 先短暂自旋
  for(int i = 0; i < 100; i++){
    if(__sync_bool_compare_and_swap(&m->state, 0, 1))
      return 0;
    __asm volatile("nop");
  }
  // 阻塞等待
  for(;;){
    int cur = __atomic_load_n(&m->state, __ATOMIC_SEQ_CST);
    if(cur == 0 && __sync_bool_compare_and_swap(&m->state, 0, 2))
      return 0;
    if(cur != 2)
      __sync_lock_test_and_set(&m->state, 2);
    futex((void *)&m->state, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 2, 0, 0, 0);
  }
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
  return __sync_bool_compare_and_swap(&m->state, 0, 1) ? 0 : -1;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
  int prev = __sync_lock_test_and_set(&m->state, 0);
  if(prev == 2){
    futex((void *)&m->state, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
  }
  return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{ (void)m; return 0; }

int pthread_cond_init(pthread_cond_t *c, const void *attr)
{
  (void)attr;
  c->seq = 0;
  return 0;
}

static int
cond_wait_internal(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *ts)
{
  int seq = __atomic_load_n(&c->seq, __ATOMIC_SEQ_CST);
  pthread_mutex_unlock(m);
  int r = futex((void *)&c->seq, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, seq, ts, 0, 0);
  (void)r;
  pthread_mutex_lock(m);
  return 0;
}

int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
  return cond_wait_internal(c, m, 0);
}

int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *ts)
{
  return cond_wait_internal(c, m, ts);
}

int pthread_cond_signal(pthread_cond_t *c)
{
  __sync_add_and_fetch(&c->seq, 1);
  futex((void *)&c->seq, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
  return 0;
}

int pthread_cond_broadcast(pthread_cond_t *c)
{
  __sync_add_and_fetch(&c->seq, 1);
  futex((void *)&c->seq, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1 << 30, 0, 0, 0);
  return 0;
}

int pthread_cond_destroy(pthread_cond_t *c)
{ (void)c; return 0; }

// 读写锁：writer=1 表示写锁持有；waiters 用于唤醒优先写者
int pthread_rwlock_init(pthread_rwlock_t *rw, const void *attr)
{
  (void)attr;
  rw->readers = 0;
  rw->writer = 0;
  rw->waiters = 0;
  return 0;
}

int pthread_rwlock_rdlock(pthread_rwlock_t *rw)
{
  for(;;){
    while(__atomic_load_n(&rw->writer, __ATOMIC_SEQ_CST) != 0 ||
          __atomic_load_n(&rw->waiters, __ATOMIC_SEQ_CST) != 0){
      futex((void *)&rw->writer, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
    }
    __sync_add_and_fetch(&rw->readers, 1);
    // 再次确认无写者
    if(__atomic_load_n(&rw->writer, __ATOMIC_SEQ_CST) == 0)
      return 0;
    __sync_sub_and_fetch(&rw->readers, 1);
  }
}

int pthread_rwlock_wrlock(pthread_rwlock_t *rw)
{
  __sync_add_and_fetch(&rw->waiters, 1);
  for(;;){
    if(__sync_bool_compare_and_swap(&rw->writer, 0, 1)){
      // 等待读者退出
      for(;;){
        int r = __atomic_load_n(&rw->readers, __ATOMIC_SEQ_CST);
        if(r == 0) break;
        futex((void *)&rw->readers, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, r, 0, 0, 0);
      }
      __sync_sub_and_fetch(&rw->waiters, 1);
      return 0;
    }
    futex((void *)&rw->writer, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
  }
}

int pthread_rwlock_unlock(pthread_rwlock_t *rw)
{
  if(__atomic_load_n(&rw->writer, __ATOMIC_SEQ_CST)){
    __atomic_store_n(&rw->writer, 0, __ATOMIC_SEQ_CST);
    futex((void *)&rw->writer, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1 << 30, 0, 0, 0);
    return 0;
  }
  int r = __sync_sub_and_fetch(&rw->readers, 1);
  if(r == 0 && __atomic_load_n(&rw->waiters, __ATOMIC_SEQ_CST) > 0){
    futex((void *)&rw->readers, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
  }
  return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *rw)
{ (void)rw; return 0; }

// 简单计数信号量
int sem_init(sem_t *s, int pshared, unsigned int value)
{
  (void)pshared;
  s->value = (int)value;
  return 0;
}

int sem_wait(sem_t *s)
{
  for(;;){
    int v = __atomic_load_n(&s->value, __ATOMIC_SEQ_CST);
    if(v > 0 && __sync_bool_compare_and_swap(&s->value, v, v - 1))
      return 0;
    futex((void *)&s->value, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, v, 0, 0, 0);
  }
}

int sem_post(sem_t *s)
{
  int v = __sync_add_and_fetch(&s->value, 1);
  if(v <= 0){
    futex((void *)&s->value, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, 0, 0, 0);
  }
  return 0;
}

int sem_destroy(sem_t *s)
{ (void)s; return 0; }
