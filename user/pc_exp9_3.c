#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/meminfo.h"
#include "user/user.h"

static void
dump_pc(const char *tag)
{
  struct meminfo mi;
  if(pcstat(&mi) < 0){
    printf("%s: pcstat 失败\n", tag);
    exit(1);
  }
  printf("%s: hits=%d misses=%d evicted=%d\n",
         tag, (int)mi.pc_hits, (int)mi.pc_misses, (int)mi.pc_evicted);
}

static void
make_file(const char *path, int bytes)
{
  unlink(path);
  int fd = open(path, O_CREATE | O_RDWR);
  if(fd < 0){
    printf("open %s 失败\n", path);
    exit(1);
  }
  char buf[512];
  for(int i = 0; i < (int)sizeof(buf); i++)
    buf[i] = (char)(i * 7);

  int left = bytes;
  while(left > 0){
    int n = left > (int)sizeof(buf) ? (int)sizeof(buf) : left;
    if(write(fd, buf, n) != n){
      printf("write 失败\n");
      exit(1);
    }
    left -= n;
  }
  close(fd);
}

static void
read_file_twice(const char *path)
{
  char buf[512];
  for(int round = 1; round <= 2; round++){
    int fd = open(path, 0);
    if(fd < 0){
      printf("open %s 失败\n", path);
      exit(1);
    }
    int nread = 0;
    for(;;){
      int n = read(fd, buf, sizeof(buf));
      if(n < 0){
        printf("read 失败\n");
        exit(1);
      }
      if(n == 0)
        break;
      nread += n;
    }
    close(fd);
    printf("round%d read_bytes=%d\n", round, nread);
    dump_pc(round == 1 ? "pcstat(after round1)" : "pcstat(after round2)");
    printf("\n");
  }
}

int
main(int argc, char **argv)
{
  int bytes = 256 * 1024; // 256KB
  int reclaim_pages = 64;
  if(argc >= 2) bytes = atoi(argv[1]);
  if(argc >= 3) reclaim_pages = atoi(argv[2]);

  printf("pagecache 命中率/回收统计截图（待插图）\n");
  printf("说明：创建文件 pcbench，连续读两遍观察 hit/miss；随后 pcreclaim(%d) 观察回收/驱逐。\n\n",
         reclaim_pages);

  dump_pc("pcstat(initial)");
  printf("\n");

  make_file("pcbench", bytes);
  printf("created pcbench size=%d bytes\n\n", bytes);

  read_file_twice("pcbench");

  printf("pcreclaim(%d)...\n", reclaim_pages);
  pcreclaim(reclaim_pages);
  dump_pc("pcstat(after reclaim)");

  printf("\nOK\n");
  exit(0);
}
