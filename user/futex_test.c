#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"
#include "futex.h"

// Robust futex handshake test
static volatile int state = 0; // 0:init, 1:child waiting, 2:wake

static void child_fn(void *arg)
{
  (void)arg;
  __atomic_store_n(&state, 1, __ATOMIC_SEQ_CST);
  printf("child: ready\n");
  for(;;){
    int v = __atomic_load_n(&state, __ATOMIC_SEQ_CST);
    if(v == 2) break;
    // Sleep only when state==1 to avoid spurious wake issues
    futex((void*)&state, FUTEX_WAIT, 1, 0, 0, 0);
  }
  printf("child: woken\n");
  exit(0);
}

int main(void)
{
  // independent user stack for child
  char *base = sbrk(2 * PGSIZE);
  if(base == (char*)-1){
    printf("futex_test: sbrk failed\n");
    exit(1);
  }
  uint64 top = (uint64)base + 2 * PGSIZE;
  uint64 sp = (top - 16) & ~((uint64)0xF);

  int pid = clone((void(*)(void*))child_fn, 0, (void*)sp);
  if(pid < 0){
    printf("futex_test: clone failed\n");
    exit(1);
  }
  // Wait until child state==1
  while(__atomic_load_n(&state, __ATOMIC_SEQ_CST) != 1)
    pause(1);

  __atomic_store_n(&state, 2, __ATOMIC_SEQ_CST);
  int w = futex((void*)&state, FUTEX_WAKE, 1, 0, 0, 0);
  printf("main: wake result=%d\n", w);
  int st = 0;
  wait(&st);
  printf("futex_test: OK\n");
  exit(0);
}

