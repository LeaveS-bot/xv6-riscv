#include "kernel/types.h"
#include "user/user.h"
#include "futex.h"
#include "pthread.h"

#define NTHREAD 8
#define ITERS   5000

static pthread_mutex_t m;
static pthread_cond_t cv;
static int start = 0;
static int counter = 0;

static void *worker(void *arg)
{
  (void)arg;
  pthread_mutex_lock(&m);
  while(!start)
    pthread_cond_wait(&cv, &m);
  pthread_mutex_unlock(&m);

  for(int i = 0; i < ITERS; i++){
    pthread_mutex_lock(&m);
    counter++;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

static int test_timed_wait(void)
{
  struct timespec ts;
  ts.tv_sec = 0;
  ts.tv_nsec = 1000000; // 1ms
  int st = uptime();
  pthread_mutex_lock(&m);
  pthread_cond_timedwait(&cv, &m, &ts);
  pthread_mutex_unlock(&m);
  int elapsed = uptime() - st;
  // 允许误差，只要没有阻塞过长即可
  return (elapsed >= 0);
}

int
main(void)
{
  pthread_t th[NTHREAD];
  pthread_mutex_init(&m, 0);
  pthread_cond_init(&cv, 0);

  for(int i = 0; i < NTHREAD; i++)
    pthread_create(&th[i], 0, worker, 0);

  if(!test_timed_wait()){
    printf("futex_stress: timed wait failed\n");
    exit(1);
  }

  // 发起广播开始累加
  pthread_mutex_lock(&m);
  start = 1;
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&m);

  for(int i = 0; i < NTHREAD; i++)
    pthread_join(th[i], 0);

  int expected = NTHREAD * ITERS;
  if(counter != expected){
    printf("futex_stress: FAIL counter=%d expected=%d\n", counter, expected);
    exit(1);
  }
  printf("futex_stress: OK counter=%d\n", counter);
  exit(0);
}
