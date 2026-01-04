#include "kernel/types.h"
#include "kernel/meminfo.h"
#include "user/user.h"
#include "kernel/fcntl.h"
#include "kernel/param.h"

static void usage(void){
  printf("pctool stats | reclaim N\n");
  exit(1);
}

int
main(int argc, char **argv)
{
  if(argc < 2) usage();
  if(strcmp(argv[1], "stats") == 0){
    struct meminfo mi;
    if(pcstat(&mi) < 0){
      printf("pcstat failed\n");
      exit(1);
    }
    printf("pagecache hits %d misses %d evicted %d\n", (int)mi.pc_hits, (int)mi.pc_misses, (int)mi.pc_evicted);
    exit(0);
  } else if(strcmp(argv[1], "reclaim") == 0){
    if(argc < 3) usage();
    int n = atoi(argv[2]);
    int r = pcreclaim(n);
    printf("reclaimed %d pages\n", r);
    exit(0);
  }
  usage();
  return 0;
}
