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
touch_sparse(char *base, int npages, int stride_pages, int do_write)
{
  for(int i = 0; i < npages; i += stride_pages){
    char *p = base + (uint64)i * PGSIZE;
    if(do_write)
      p[0] = (char)i;
    else
      (void)p[0];
  }
}

int
main(int argc, char **argv)
{
  int npages = 1024;      // 4MB
  int stride = 64;        // 每 64 页触碰一次
  if(argc >= 2) npages = atoi(argv[1]);
  if(argc >= 3) stride = atoi(argv[2]);

  printf("Lazy vs Eager 实验输出截图（待插图）\n");
  printf("说明：\n");
  printf("- eager: sbrk 立即分配页表+物理页（free_pages 立刻下降）；\n");
  printf("- lazy : sbrklazy 只增长 sz，访问时才分配（先读->zero_page+COW；写->真正分配）。\n\n");

  dump_mem("[0] 起始内存");

  // -------- eager --------
  printf("\n=== eager: sbrk(%d pages) ===\n", npages);
  int t0 = uptime();
  char *e = sbrk(npages * PGSIZE);
  if(e == SBRK_ERROR){
    printf("eager sbrk 失败\n");
    exit(1);
  }
  // eager 已分配，做稀疏触碰主要用于验证可访问
  touch_sparse(e, npages, stride, 1);
  int t1 = uptime();
  printf("ticks=%d base=%p\n", t1 - t0, e);
  dump_mem("mem(after eager)");

  // 回收 eager 区域（避免影响后续对比）
  if(sbrk(-npages * PGSIZE) == SBRK_ERROR){
    printf("eager shrink 失败\n");
    exit(1);
  }
  dump_mem("mem(after eager free)");

  // -------- lazy --------
  printf("\n=== lazy: sbrklazy(%d pages) ===\n", npages);
  t0 = uptime();
  char *l = sbrklazy(npages * PGSIZE);
  if(l == SBRK_ERROR){
    printf("lazy sbrklazy 失败\n");
    exit(1);
  }
  t1 = uptime();
  printf("ticks=%d base=%p\n", t1 - t0, l);
  dump_mem("mem(after sbrklazy, before touch)");

  printf("\n[1] 稀疏读取（触发 zero_page+COW 映射，不消耗 free_pages）\n");
  touch_sparse(l, npages, stride, 0);
  dump_mem("mem(after sparse read)");

  printf("\n[2] 稀疏写入（触发 COW 分裂，开始消耗 free_pages）\n");
  touch_sparse(l, npages, stride, 1);
  dump_mem("mem(after sparse write)");

  printf("\nOK\n");
  exit(0);
}

