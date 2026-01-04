#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/meminfo.h"
#include "user/user.h"

static void
dump_mem(const char *tag)
{
  struct meminfo mi;
  if(meminfo(&mi) < 0){
    printf("%s: meminfo 失败\n", tag);
    exit(1);
  }
  printf("%s: free_pages=%d total_pages=%d\n",
         tag, (int)mi.free_pages, (int)mi.total_pages);
}

static void
touch_pages(char *base, int npages, int stride_pages)
{
  for(int i = 0; i < npages; i += stride_pages){
    char *p = base + (uint64)i * PGSIZE;
    p[0] = (char)i;
  }
}

static void
write_pages(char *base, int npages, int stride_pages)
{
  for(int i = 0; i < npages; i += stride_pages){
    char *p = base + (uint64)i * PGSIZE;
    p[0] = (char)(p[0] + 1);
  }
}

int
main(int argc, char **argv)
{
  int npages = 256;        // 1MB
  int write_stride = 32;   // 写入每 32 页触发一次 COW
  if(argc >= 2) npages = atoi(argv[1]);
  if(argc >= 3) write_stride = atoi(argv[2]);

  printf("COW fork 实验输出截图（待插图）\n");
  printf("说明：分两组对比：\n");
  printf("A) 子进程不写入：只验证 fork 后共享映射占用更小；\n");
  printf("B) 子进程写入每 %d 页：触发 COW 分裂并消耗额外物理页。\n\n", write_stride);

  dump_mem("[0] 起始内存");

  // 预先分配并触摸，确保是“真实已分配的用户页”，便于观察 COW 行为。
  char *base = sbrk(npages * PGSIZE);
  if(base == SBRK_ERROR){
    printf("sbrk 失败\n");
    exit(1);
  }
  touch_pages(base, npages, 1);

  dump_mem("[1] 分配并触摸后");
  printf("region: base=%p pages=%d (%d KB)\n\n", base, npages, npages * 4);

  // ---------- A) 子进程不写 ----------
  printf("=== A) 子进程不写入（主要观察 fork 开销与共享）===\n");
  int t0 = uptime();
  int pid = fork();
  if(pid < 0){
    printf("fork 失败\n");
    exit(1);
  }
  if(pid == 0){
    // 读一下，确保页仍可访问；不写入。
    volatile int sum = 0;
    for(int i = 0; i < npages; i += 64){
      sum += base[(uint64)i * PGSIZE];
    }
    (void)sum;
    exit(0);
  }
  wait(0);
  int t1 = uptime();
  printf("fork+wait ticks=%d\n", t1 - t0);
  dump_mem("mem(after A)");
  printf("\n");

  // ---------- B) 子进程写入触发 COW ----------
  printf("=== B) 子进程写入触发 COW（观察分裂带来的页消耗）===\n");
  t0 = uptime();
  pid = fork();
  if(pid < 0){
    printf("fork 失败\n");
    exit(1);
  }
  if(pid == 0){
    write_pages(base, npages, write_stride);
    exit(0);
  }
  wait(0);
  t1 = uptime();
  printf("fork+write+wait ticks=%d\n", t1 - t0);
  dump_mem("mem(after B)");

  printf("\nOK\n");
  exit(0);
}

