// 史方荣改的：最简 FAT32 镜像生成器（短文件名 + 只读需求满足）
// 用法：./mkfat32/mkfat32 fs_fat32.img user/_init user/_sh

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#define SECTOR_SIZE 512
#define SPC 2 // sectors per cluster -> 1024B cluster，与 xv6 BSIZE 对齐
#define RESERVED_SECTORS 32
#define FAT_COUNT 1
#define TOTAL_SECTORS (131072) // 64MB 镜像

static void die(const char *msg) { perror(msg); exit(1); }

struct bpb {
  uint8_t jmp[3];
  char oem[8];
  uint16_t bytes_per_sector;
  uint8_t sectors_per_cluster;
  uint16_t reserved;
  uint8_t fats;
  uint16_t root_entries;
  uint16_t total16;
  uint8_t media;
  uint16_t fat_size16;
  uint16_t sectors_per_track;
  uint16_t heads;
  uint32_t hidden;
  uint32_t total32;
  uint32_t fat_size32;
  uint16_t flags;
  uint16_t version;
  uint32_t root_cluster;
  uint16_t fsinfo;
  uint16_t bk_boot;
  uint8_t reserved2[12];
  uint8_t drive;
  uint8_t nt_flags;
  uint8_t sig;
  uint32_t volume_id;
  char label[11];
  char type_label[8];
} __attribute__((packed));

struct fsinfo {
  uint32_t lead_sig;
  uint8_t reserved1[480];
  uint32_t struc_sig;
  uint32_t free_count;
  uint32_t next_free;
  uint8_t reserved2[12];
  uint32_t trail_sig;
} __attribute__((packed));

struct dirent_short {
  char name[11];
  uint8_t attr;
  uint8_t ntres;
  uint8_t crt_time_tenth;
  uint16_t crt_time;
  uint16_t crt_date;
  uint16_t lst_acc_date;
  uint16_t fst_clus_hi;
  uint16_t wrt_time;
  uint16_t wrt_date;
  uint16_t fst_clus_lo;
  uint32_t file_size;
} __attribute__((packed));

static uint32_t fat_start, data_start, fat_sectors, cluster_count;

static void write_sector(int fd, uint32_t lba, const void *buf, size_t n) {
  if(pwrite(fd, buf, n, (off_t)lba * SECTOR_SIZE) != (ssize_t)n) die("pwrite");
}

static uint32_t next_cluster(uint32_t cl) { return cl + 1; }

static void set_fat(int fd, uint32_t cl, uint32_t val) {
  off_t off = (off_t)fat_start * SECTOR_SIZE + cl * 4;
  if(pwrite(fd, &val, 4, off) != 4) die("pwrite fat");
}

static void write_bpb(int fd) {
  uint8_t sector[SECTOR_SIZE];
  memset(sector, 0, sizeof(sector));
  struct bpb *b = (struct bpb *)sector;
  b->jmp[0] = 0xEB; b->jmp[1] = 0x58; b->jmp[2] = 0x90;
  memcpy(b->oem, "MKFAT32 ", 8);
  b->bytes_per_sector = SECTOR_SIZE;
  b->sectors_per_cluster = SPC;
  b->reserved = RESERVED_SECTORS;
  b->fats = FAT_COUNT;
  b->root_entries = 0;
  b->total16 = 0;
  b->media = 0xF8;
  b->fat_size16 = 0;
  b->sectors_per_track = 63;
  b->heads = 255;
  b->hidden = 0;
  b->total32 = TOTAL_SECTORS;
  b->fat_size32 = fat_sectors;
  b->flags = 0;
  b->version = 0;
  b->root_cluster = 2;   // 根目录 cluster
  b->fsinfo = 1;         // FSInfo 扇区
  b->bk_boot = 6;        // 备份引导扇区
  b->drive = 0x80;
  b->nt_flags = 0;
  b->sig = 0x29;
  b->volume_id = 0x12345678;
  memcpy(b->label, "FAT32VOL   ", 11);
  memcpy(b->type_label, "FAT32   ", 8);
  sector[510] = 0x55; sector[511] = 0xAA;
  write_sector(fd, 0, sector, sizeof(sector));

  // backup boot sector
  write_sector(fd, b->bk_boot, sector, sizeof(sector));

  // FSInfo sector
  struct fsinfo fi;
  memset(&fi, 0, sizeof(fi));
  fi.lead_sig = 0x41615252;
  fi.struc_sig = 0x61417272;
  fi.free_count = 0xFFFFFFFF;
  fi.next_free = 0xFFFFFFFF;
  fi.trail_sig = 0xAA550000;
  write_sector(fd, b->fsinfo, &fi, sizeof(fi));
}

static void write_dirent(int fd, uint32_t cluster, int index, const char *name, uint8_t attr, uint32_t clus, uint32_t size) {
  uint8_t buf[SECTOR_SIZE * SPC];
  off_t off = (off_t)(data_start + (cluster - 2) * SPC) * SECTOR_SIZE;
  if(pread(fd, buf, sizeof(buf), off) != sizeof(buf)) memset(buf, 0, sizeof(buf));
  struct dirent_short *de = (struct dirent_short *)buf + index;
  memset(de, ' ', 11);
  int i = 0, j = 0;
  while(name[i] && j < 11){
    char c = name[i++];
    if(c == '.'){ j = 8; continue; }
    if(c >= 'a' && c <= 'z') c -= 32;
    de->name[j++] = c;
  }
  de->attr = attr;
  de->fst_clus_lo = clus & 0xFFFF;
  de->fst_clus_hi = clus >> 16;
  de->file_size = size;
  write_sector(fd, data_start + (cluster - 2) * SPC, buf, sizeof(buf));
}

static uint32_t write_file(int fd, uint32_t start_cluster, const char *path) {
  int infd = open(path, O_RDONLY);
  if(infd < 0) die("open input");
  uint8_t buf[SECTOR_SIZE * SPC];
  uint32_t cl = start_cluster;
  uint32_t first = cl;
   uint32_t last = cl;
  ssize_t r;
  uint32_t bytes_written = 0;
  while((r = read(infd, buf, sizeof(buf))) > 0){
    if(r < (ssize_t)sizeof(buf))
      memset(buf + r, 0, sizeof(buf) - r);
    write_sector(fd, data_start + (cl - 2) * SPC, buf, sizeof(buf));
    bytes_written += r;
    uint32_t next = r == (ssize_t)sizeof(buf) ? next_cluster(cl) : 0x0FFFFFFF;
    set_fat(fd, cl, next);
    last = cl;
    if(next == 0x0FFFFFFF)
      break;
    cl = next;
  }
  // 确保最后一簇结束标记
  set_fat(fd, last, 0x0FFFFFFF);
  close(infd);
  return bytes_written;
}

int main(int argc, char **argv){
  if(argc < 3){
    fprintf(stderr, "usage: %s IMAGE FILE...\n", argv[0]);
    return 1;
  }

  const char *img = argv[1];
  int fd = open(img, O_CREAT | O_TRUNC | O_RDWR, 0666);
  if(fd < 0) die("open image");

  // 预分配镜像大小
  if(ftruncate(fd, (off_t)TOTAL_SECTORS * SECTOR_SIZE) != 0) die("ftruncate");

  // 计算 FAT 大小和数据区起始（迭代收敛，确保簇计数一致）
  fat_start = RESERVED_SECTORS;
  fat_sectors = 1;
  while(1){
    uint32_t data_sectors = TOTAL_SECTORS - RESERVED_SECTORS - fat_sectors;
    uint32_t clcnt = data_sectors / SPC;
    uint32_t need_fat = (clcnt + 2) * 4 / SECTOR_SIZE;
    if((clcnt + 2) * 4 % SECTOR_SIZE)
      need_fat++;
    if(need_fat == fat_sectors){
      cluster_count = clcnt;
      break;
    }
    fat_sectors = need_fat;
  }
  data_start = RESERVED_SECTORS + fat_sectors;
  if(data_start % 2){ // 确保数据区起始对齐到 1024B 块，便于 BSIZE=1024 的 bread //史方荣改的
    fat_sectors++;
    data_start++;
  }

  write_bpb(fd);

  // 清零 FAT 与数据区
  uint8_t zero[SECTOR_SIZE];
  memset(zero, 0, sizeof(zero));
  for(uint32_t s = fat_start; s < data_start; s++)
    write_sector(fd, s, zero, sizeof(zero));
  // 初始化 FAT[0], FAT[1], root cluster=2
  set_fat(fd, 0, 0x0FFFFFF8);
  set_fat(fd, 1, 0xFFFFFFFF);
  set_fat(fd, 2, 0x0FFFFFFF);

  // 写入文件，从 cluster 3 开始
  uint32_t next_free = 3;
  for(int i = 2; i < argc; i++){
    const char *p = argv[i];
    const char *target = 0;
    // 支持 "src:dst" 形式，否则默认用去掉前导'_'的 basename //史方荣改的
    const char *colon = strchr(p, ':');
    char namebuf[64];
    if(colon){
      size_t srclen = colon - p;
      memcpy(namebuf, p, srclen);
      namebuf[srclen] = 0;
      p = namebuf;
      target = colon + 1;
    }

    uint32_t cl = next_free;
    uint32_t sz = write_file(fd, cl, p);
    // 更新 FAT 终止
    // write_file 已设置链终止
    // 目录项
    const char *slash = strrchr(p, '/');
    const char *name = target ? target : (slash ? slash + 1 : p);
    if(name[0] == '_' && name[1] != 0)
      name = name + 1;
    write_dirent(fd, 2, i-2, name, 0x20, cl, sz);
    // 简单推进 next_free（假设文件占用少量 cluster）
    next_free = cl + (sz + SECTOR_SIZE*SPC - 1)/(SECTOR_SIZE*SPC);
  }

  close(fd);
  return 0;
}
