#include "kernel/types.h"
#include "user/user.h"

// 目的：演示 schedctl 能在运行时切换策略，并观察“睡眠/交互型”线程在重负载下的唤醒延迟差异。
// 输出设计为一屏可截图：每种策略输出一次统计。

static int
hog_child(void)
{
  volatile uint64 x = 1;
  for(;;){
    // 忙等消耗 CPU
    for(int i = 0; i < 50000; i++){
      x = x * 1103515245 + 12345;
    }
    // 周期性触发 syscall，便于父进程 kill() 生效
    uptime();
  }
  return 0;
}

static void
run_case(int pol, int hogs, int rounds)
{
  if(schedctl(pol) < 0){
    printf("schedctl(%d) 失败\n", pol);
    exit(1);
  }
  printf("=== policy=%s hogs=%d rounds=%d ===\n",
         (pol == SCHED_MLFQ) ? "MLFQ" : "FAIR",
         hogs, rounds);

  int pids[16];
  if(hogs > 16) hogs = 16;
  for(int i = 0; i < hogs; i++){
    int pid = fork();
    if(pid < 0){
      printf("fork 失败\n");
      exit(1);
    }
    if(pid == 0){
      hog_child();
      exit(0);
    }
    pids[i] = pid;
  }

  int min_delay = 1<<30;
  int max_delay = 0;
  int sum_delay = 0;

  for(int i = 0; i < rounds; i++){
    int t0 = uptime();
    // 交互型：每轮 sleep 1 tick，测量从 sleep 到醒来的实际 tick 差值
    pause(1);
    int t1 = uptime();
    int d = t1 - t0;
    if(d < min_delay) min_delay = d;
    if(d > max_delay) max_delay = d;
    sum_delay += d;
  }

  // 回收 hog 子进程
  for(int i = 0; i < hogs; i++){
    kill(pids[i]);
  }
  for(int i = 0; i < hogs; i++){
    wait(0);
  }

  // d=1 表示没有额外调度延迟；d>1 表示被其它 runnable 进程挤压。
  printf("wake_delay_ticks: min=%d avg=%d max=%d (理想值=1)\n\n",
         min_delay, sum_delay / rounds, max_delay);
}

int
main(int argc, char **argv)
{
  int hogs = 6;
  int rounds = 60;
  if(argc >= 2) hogs = atoi(argv[1]);
  if(argc >= 3) rounds = atoi(argv[2]);

  printf("schedctl 切换策略演示\n");
  printf("说明：先切到 MLFQ 再切到 FAIR，并在 %d 个 CPU hog 干扰下测量 pause(1) 的唤醒延迟。\n\n", hogs);

  run_case(SCHED_MLFQ, hogs, rounds);
  run_case(SCHED_FAIR, hogs, rounds);

  printf("OK\n");
  exit(0);
}
