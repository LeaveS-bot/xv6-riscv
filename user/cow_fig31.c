#include "kernel/types.h"
#include "kernel/riscv.h"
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
dump_map(const char *who, void *addr)
{
  struct vmmapinfo mi;
  if(vmmapinfo(addr, &mi) < 0){
    printf("%s: vmmapinfo 失败\n", who);
    exit(1);
  }
  if(!mi.present){
    printf("%s: va=%p 未映射\n", who, addr);
    return;
  }
  printf("%s: va=%p page_va=%p pa=%p flags=%p [",
         who, addr, (void*)mi.va, (void*)mi.pa, (void*)mi.flags);
  print_flags(mi.flags);
  printf("] cow_ref=%d zero=%d\n", mi.cow_ref, mi.is_zero);
}

int
main(int argc, char **argv)
{
  (void)argc; (void)argv;

  printf("COW fork 建立共享与写时分裂流程\n");
  printf("说明：下面会打印同一虚拟页在 fork 前/后、写入前/后的 (pa, flags, cow_ref)\n");
  printf("flags 中 C 表示 PTE_COW，W 表示可写。\n\n");

  char *p = sbrk(PGSIZE);
  if(p == SBRK_ERROR){
    printf("sbrk 失败\n");
    exit(1);
  }

  // 确保该页已被实际分配/映射，并写入一个初值。
  p[0] = 'A';
  p[PGSIZE - 1] = 'Z';

  printf("[1] fork 前（父进程）\n");
  dump_map("parent(before fork)", p);
  printf("parent read p[0]=%d\n\n", p[0]);

  int pid = fork();
  if(pid < 0){
    printf("fork 失败\n");
    exit(1);
  }
  if(pid == 0){
    printf("[2] fork 后（子进程，写入前：应为只读+COW，共享同一 pa）\n");
    dump_map("child(before write)", p);
    printf("child read p[0]=%d\n\n", p[0]);

    printf("[3] 子进程写入触发 COW fault（应分裂为新 pa，flags 去掉 C 加上 W）\n");
    p[0] = 'B';
    dump_map("child(after write)", p);
    printf("child read p[0]=%d\n\n", p[0]);
    exit(0);
  }

  wait(0);
  printf("[4] 子进程写完退出后（父进程仍指向旧 pa，仍可能保持 COW/只读）\n");
  dump_map("parent(after child)", p);
  printf("parent read p[0]=%d\n", p[0]);
  exit(0);
}
