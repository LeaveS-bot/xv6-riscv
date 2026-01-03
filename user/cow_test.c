#include "kernel/types.h"
#include "user/user.h"

// Simple COW check: fork then write; child and parent see independent values.
int main(void)
{
  char *p = sbrk(4096);
  if(p == (char*)-1){ printf("cow_test: sbrk failed\n"); exit(1);} 
  p[0] = 'A';
  int pid = fork();
  if(pid < 0){ printf("cow_test: fork failed\n"); exit(1);} 
  if(pid == 0){
    // child: write to trigger COW
    p[0] = 'B';
    printf("cow_test: child p[0]=%c\n", p[0]);
    exit(0);
  }
  int st=0; wait(&st);
  // parent should still see 'A'
  printf("cow_test: parent p[0]=%c (expect A)\n", p[0]);
  if(p[0] != 'A'){ printf("cow_test: FAIL\n"); exit(1);} 
  printf("cow_test: OK\n");
  exit(0);
}

