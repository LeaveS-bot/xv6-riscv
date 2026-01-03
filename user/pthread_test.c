#include "kernel/types.h"
#include "user/user.h"
#include "pthread.h"

static pthread_mutex_t m;
static volatile int counter = 0;

static void *worker(void *arg)
{
  int iters = (int)(uint64)arg;
  for(int i = 0; i < iters; i++){
    pthread_mutex_lock(&m);
    counter++;
    pthread_mutex_unlock(&m);
  }
  return (void*)0;
}

int main(void)
{
  const int nthr = 4;
  const int iters = 10000;
  pthread_t th[nthr];
  pthread_mutex_init(&m, 0);

  for(int i = 0; i < nthr; i++)
    pthread_create(&th[i], 0, worker, (void*)(uint64)iters);
  for(int i = 0; i < nthr; i++)
    pthread_join(th[i], 0);

  int expected = nthr * iters;
  if(counter != expected){
    printf("pthread_test: FAIL counter=%d expected=%d\n", counter, expected);
    exit(1);
  }
  printf("pthread_test: OK counter=%d\n", counter);
  exit(0);
}

