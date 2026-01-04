#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/meminfo.h"
#include "kernel/vmmapinfo.h"
#include "user/user.h"

static void
print_flags(uint64 flags)
{
  printf("%c%c%c%c%c%c",
         (flags & VM_PTE_V) ? 'V' : '-',
         (flags & VM_PTE_R) ? 'R' : '-',
         (flags & VM_PTE_W) ? 'W' : '-',
         (flags & VM_PTE_X) ? 'X' : '-',
         (flags & VM_PTE_U) ? 'U' : '-',
         (flags & VM_PTE_COW) ? 'C' : '-');
}

static void
dump_map(const char *tag, void *addr)
{
  struct vmmapinfo mi;
  if(vmmapinfo(addr, &mi) < 0){
    printf("%s: vmmapinfo 失败\n", tag);
    exit(1);
  }
  if(!mi.present){
    printf("%s: va=%p 未映射（lazy 尚未触发分配）\n", tag, addr);
    return;
  }
  printf("%s: va=%p page_va=%p pa=%p flags=%p [",
         tag, addr, (void*)mi.va, (void*)mi.pa, (void*)mi.flags);
  print_flags(mi.flags);
  printf("] cow_ref=%d zero=%d\n", mi.cow_ref, mi.is_zero);
}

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

int
main(int argc, char **argv)
{
  (void)argc; (void)argv;

  printf("Lazy Allocation 访问触发缺页分配\n");
  printf("说明：sbrklazy 只增加 sz，不映射物理页；首次读会映射 zero_page+COW，首次写会分配新页。\n\n");

  dump_mem("[0] 起始内存统计");

  char *base = sbrklazy(4 * PGSIZE);
  if(base == SBRK_ERROR){
    printf("sbrklazy 失败\n");
    exit(1);
  }

  char *p = base + 2 * PGSIZE; // 选取中间页作为观测点

  printf("[1] sbrklazy 后（尚未访问该页）\n");
  dump_map("map(before touch)", p);
  dump_mem("mem(after sbrklazy)");
  printf("\n");

  printf("[2] 首次读取 p[0]（触发缺页：映射 zero_page + COW）\n");
  int v = p[0];
  printf("read p[0]=%d\n", v);
  dump_map("map(after read)", p);
  dump_mem("mem(after read)");
  printf("\n");

  printf("[3] 首次写入 p[0]（触发 COW fault：分配新物理页并变为可写）\n");
  p[0] = 7;
  printf("write p[0]=%d\n", p[0]);
  dump_map("map(after write)", p);
  dump_mem("mem(after write)");
  printf("\n");

  printf("OK\n");
  exit(0);
}
