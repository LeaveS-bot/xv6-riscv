#include "kernel/types.h"
#include "user/user.h"

#define N 10

// 连续 fork+写，验证 COW 不破坏父进程数据
int
main(void)
{
  char *p = sbrk(4096);
  if(p == (char*)-1){
    printf("cow_pressure: sbrk fail\n");
    exit(1);
  }
  p[0] = 'P';
  for(int i = 0; i < N; i++){
    int pid = fork();
    if(pid < 0){
      printf("cow_pressure: fork fail at %d\n", i);
      exit(1);
    }
    if(pid == 0){
      p[0] = 'A' + i;
      exit(0);
    }
    int st = 0;
    wait(&st);
    if(p[0] != 'P'){
      printf("cow_pressure: FAIL iter %d got %c\n", i, p[0]);
      exit(1);
    }
  }
  printf("cow_pressure: OK\n");
  exit(0);
}
