#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fs.h"
#include "user/user.h"

// 目的：给报告截图用，展示“VFS 模式下目录读取(readdir) 与 ls 类似输出”。
// 注意：这里用的是 read(fd, &dirent, sizeof(dirent)) 的方式遍历目录项，
// 走的是 VFS/vnode 的目录 read 路径（具体后端可为 xv6fs 或 FAT32）。

static void
listdir(const char *path)
{
  int fd = open(path, 0);
  if(fd < 0){
    printf("open %s 失败\n", path);
    return;
  }

  struct stat st;
  if(fstat(fd, &st) < 0){
    printf("fstat %s 失败\n", path);
    close(fd);
    return;
  }

  if(st.type != T_DIR){
    printf("%s 不是目录\n", path);
    close(fd);
    return;
  }

  printf("=== readdir: %s ===\n", path);
  struct dirent de;
  char buf[256], *p;

  if(strlen(path) + 1 + DIRSIZ + 1 > sizeof(buf)){
    printf("path 太长\n");
    close(fd);
    return;
  }
  strcpy(buf, path);
  p = buf + strlen(buf);
  if(p > buf && p[-1] != '/')
    *p++ = '/';

  while(read(fd, &de, sizeof(de)) == sizeof(de)){
    if(de.inum == 0)
      continue;
    memmove(p, de.name, DIRSIZ);
    p[DIRSIZ] = 0;

    struct stat st2;
    if(stat(buf, &st2) < 0){
      printf("%s (stat 失败)\n", p);
      continue;
    }
    printf("%s type=%d inum=%d size=%p\n",
           p, st2.type, st2.ino, (void*)st2.size);
  }
  printf("\n");
  close(fd);
}

int
main(int argc, char **argv)
{
  printf("VFS 模式下 ls/readdir 输出\n");
  printf("说明：下面展示对目录执行 readdir 的输出（与 ls 同源数据）。\n\n");

  if(argc < 2){
    listdir(".");
    listdir("/");
  } else {
    for(int i = 1; i < argc; i++){
      listdir(argv[i]);
    }
  }
  printf("OK\n");
  exit(0);
}
