#include "kernel/types.h"
#include "kernel/meminfo.h"
#include "user/user.h"

int
main(void)
{
  struct meminfo mi;
  if(meminfo(&mi) < 0){
    printf("meminfo: syscall failed\n");
    exit(1);
  }
  printf("total_pages %d free_pages %d slab_pages %d slab_objs %d\n",
         (int)mi.total_pages, (int)mi.free_pages, (int)mi.slab_pages, (int)mi.slab_objects);
  printf("pagecache hits %d misses %d evicted %d\n",
         (int)mi.pc_hits, (int)mi.pc_misses, (int)mi.pc_evicted);
  exit(0);
}
