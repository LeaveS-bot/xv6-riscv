#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"
#include "pthread.h"

struct __thr_pack { void* (*fn)(void*); void *arg; };

static void __thread_trampoline(void *vp)
{
  struct __thr_pack *pk = (struct __thr_pack*)vp;
  void *ret = pk->fn(pk->arg);
  thread_exit(ret);
  while(1) {}
}

int pthread_create(pthread_t *tid, const void *attr,
                   void *(*start_routine)(void*), void *arg)
{
  (void)attr;
  // 为线程分配独立用户栈，避免与主线程栈冲突
  char *base = sbrk(2 * PGSIZE);
  if (base == (char*)-1)
    return -1;
  uint64 top = (uint64)base + 2 * PGSIZE;
  uint64 sp = (top - 128) & ~((uint64)0xF);
  uint64 pack_ptr = (sp - (int)sizeof(struct __thr_pack) - 16) & ~((uint64)0xF);
  struct __thr_pack *pk = (struct __thr_pack*)pack_ptr;
  pk->fn = start_routine;
  pk->arg = arg;
  int id = clone((void(*)(void*))__thread_trampoline, (void*)pack_ptr, (void*)sp);
  if (id < 0) return -1;
  if (tid) *tid = id;
  return 0;
}

int pthread_join(pthread_t thread, void **retval)
{
  return join(thread, retval);
}

void pthread_exit(void *retval)
{
  (void)retval;
  thread_exit(retval);
  while(1) {}
}

pthread_t pthread_self(void)
{
  return getpid();
}
