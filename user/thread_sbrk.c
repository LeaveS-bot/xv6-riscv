#include "kernel/types.h"
#include "user/user.h"
#include "pthread.h"

static char *gptr;

static void *worker(void *arg)
{
  (void)arg;
  gptr = sbrk(4096);
  if(gptr == (char*)-1){
    printf("thread_sbrk: sbrk fail\n");
    return (void*)1;
  }
  gptr[0] = 'T';
  gptr[4095] = 'Z';
  return (void*)0;
}

int
main(void)
{
  pthread_t th;
  if(pthread_create(&th, 0, worker, 0) != 0){
    printf("thread_sbrk: create failed\n");
    exit(1);
  }
  pthread_join(th, 0);
  if(gptr == 0 || gptr == (char*)-1){
    printf("thread_sbrk: no shared pointer\n");
    exit(1);
  }
  if(gptr[0] != 'T' || gptr[4095] != 'Z'){
    printf("thread_sbrk: FAIL (%c,%c)\n", gptr[0], gptr[4095]);
    exit(1);
  }
  printf("thread_sbrk: OK\n");
  exit(0);
}
