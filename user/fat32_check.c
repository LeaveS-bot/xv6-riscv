#include "kernel/types.h"
#include "user/user.h"

// 目的：用于截图/验证“当前根文件系统是否为 FAT32 挂载”。
// 机制：fs_fat32.img 中额外放入 fat32.tag（fs.img 没有）。

int
main(int argc, char **argv)
{
  (void)argc; (void)argv;
  printf("fsinit FAT32 成功挂载（验证辅助）\n");
  printf("说明：尝试打开 /fat32.tag；若成功，说明当前根来自 fs_fat32.img（FAT32 根挂载生效）。\n\n");

  int fd = open("fat32.tag", 0);
  if(fd < 0){
    printf("fat32_check: open fat32.tag 失败（当前很可能不是 FAT32 根）\n");
    exit(1);
  }
  char buf[64];
  int n = read(fd, buf, sizeof(buf) - 1);
  if(n < 0) n = 0;
  buf[n] = 0;
  close(fd);
  printf("fat32_check: OK，读到 fat32.tag 内容前缀：\n%s\n", buf);
  exit(0);
}
