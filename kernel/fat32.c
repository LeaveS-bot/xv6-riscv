// FAT32 简易读写驱动 //史方荣改的
#include "types.h"
#include "param.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "defs.h"
#include "fs.h"     //史方荣改的：需要 BSIZE
#include "buf.h"
#include "file.h"
#include "stat.h"
#include "vfs.h"
#include "proc.h"   //史方荣改的：调试用 myproc()
#include "fat32.h"
#include "stddef.h" //史方荣改的：为 offsetof 等

#define FAT_ATTR_DIR 0x10
#define FAT_ATTR_LFN 0x0F //史方荣改的：长文件名属性
#define FAT_EOC 0x0fffffff

struct fat_fs {
  int dev;
  struct fat_bpb bpb;
  uint fat_start;       // 扇区号
  uint data_start;      // 扇区号
  uint spc;             // sectors per cluster
  uint bps;             // bytes per sector
  // 史方荣改的：FSInfo 状态
  uint fsinfo_sector;
  uint free_count;
  uint next_free;
};

struct fat_node {
  struct fat_fs *fs;
  uint first_cluster;
  uint size;
  uchar attr;
  uint dir_cluster;  // 所在目录簇（用于更新 dirent） //史方荣改的：记录父目录
  uint dir_offset;   // 目录内偏移（字节） //史方荣改的：记录自身目录项位置
};

// 前向声明全局 vops //史方荣改的
static struct vops fat_ops;

static struct fat_fs fat;

// 史方荣改的：LFN 目录项结构
struct fat_lfn {
  uchar seq;
  ushort name1[5];
  uchar attr;
  uchar type;
  uchar checksum;
  ushort name2[6];
  ushort zero;
  ushort name3[2];
} __attribute__((packed));

// 史方荣改的：辅助函数，规范化 FAT 短名到 dirent.name
static char
fat_lower(char c)
{
  if(c >= 'A' && c <= 'Z')
    return c + 32;
  return c;
}

// 史方荣改的：本地实现 strchr，避免依赖 string.h
static const char*
strchr_local(const char *s, int ch)
{
  char c = (char)ch;
  for(; *s; s++){
    if(*s == c)
      return s;
  }
  return 0;
}

static void
fat_format_name(const uchar raw[11], char out[DIRSIZ])
{
  int len = 0;
  for(int i = 0; i < 8 && len < DIRSIZ-1; i++){
    if(raw[i] == ' ')
      break;
    out[len++] = fat_lower(raw[i]);
  }
  int ext_has = 0;
  for(int i = 8; i < 11; i++)
    if(raw[i] != ' ')
      ext_has = 1;
  if(ext_has && len < DIRSIZ-1){
    out[len++] = '.';
    for(int i = 8; i < 11 && len < DIRSIZ-1; i++){
      if(raw[i] == ' ')
        break;
      out[len++] = fat_lower(raw[i]);
    }
  }
  out[len] = 0;
}

// 史方荣改的：解码 LFN 条目中的 UTF-16LE（仅保留低字节）
static void
fat_lfn_copy(char *buf, int bufsize, int idx, ushort *src, int count)
{
  for(int i = 0; i < count; i++){
    ushort w = src[i];
    if(w == 0x0000 || w == 0xFFFF)
      return;
    int pos = idx + i;
    if(pos >= bufsize-1)
      return;
    buf[pos] = (char)(w & 0xFF);
  }
}

static uint
clus2sector(struct fat_fs *fs, uint clus)
{
  return fs->data_start + (clus - 2) * fs->spc;
}

static uint
fat_get(struct fat_fs *fs, uint clus)
{
  uint off = clus * 4;
  uint sector = fs->fat_start + (off / fs->bps);
  uint idx = (sector & 1) ? fs->bps : 0; //史方荣改的：FAT 512B 扇区映射到 1024B 缓存
  idx += off % fs->bps;

  struct buf *bp = bread(fs->dev, sector / 2);
  uint val = *(uint*)(bp->data + idx);
  brelse(bp);
  return val & 0x0fffffff;
}

static int
fat_set(struct fat_fs *fs, uint clus, uint val)
{
  uint off = clus * 4;
  uint sector = fs->fat_start + (off / fs->bps);
  uint idx = (sector & 1) ? fs->bps : 0; //史方荣改的：FAT 512B 扇区映射到 1024B 缓存
  idx += off % fs->bps;

  struct buf *bp = bread(fs->dev, sector / 2);
  *(uint*)(bp->data + idx) = val;
  bwrite(bp);
  brelse(bp);
  return 0;
}

// 史方荣改的：重扫 FAT，计算 free_count/next_free（简易 fsck）
static void
fat_recount_free(struct fat_fs *fs)
{
  uint total_sectors = fs->bpb.total32 ? fs->bpb.total32 : fs->bpb.total16;
  uint data_sectors = total_sectors - fs->bpb.reserved - fs->bpb.fats * (fs->bpb.fat_size16 ? fs->bpb.fat_size16 : fs->bpb.fat_size32);
  uint max_clus = data_sectors / fs->spc + 2;
  uint freec = 0;
  uint nextfree = 2;
  for(uint cl = 2; cl < max_clus; cl++){
    if(fat_get(fs, cl) == 0){
      freec++;
      if(nextfree == 2)
        nextfree = cl;
    }
  }
  if(nextfree >= max_clus)
    nextfree = 2;
  fs->free_count = freec;
  fs->next_free = nextfree;
}

// 史方荣改的：写回 FSInfo（仅当字段有效）
static void
fat_update_fsinfo(struct fat_fs *fs)
{
  if(fs->free_count == 0xFFFFFFFF && fs->next_free == 0)
    return; // 未初始化
  uint block = fs->fsinfo_sector / (BSIZE / 512);
  uint off = (fs->fsinfo_sector % (BSIZE / 512)) * 512;
  struct buf *bp = bread(fs->dev, block);
  struct fat_fsinfo *fi = (struct fat_fsinfo *)(bp->data + off);
  fi->lead_sig = 0x41615252;
  fi->struc_sig = 0x61417272;
  fi->free_count = fs->free_count;
  fi->next_free = fs->next_free;
  fi->trail_sig = 0xAA550000;
  bwrite(bp);
  brelse(bp);
}

static int
fat_read_cluster(struct fat_fs *fs, uint clus, int user, uint64 dst, uint off_in_clus, uint n)
{
  if(off_in_clus + n > fs->spc * fs->bps)
    return -1;
  uint sector = clus2sector(fs, clus);
  struct buf *bp = bread(fs->dev, sector / 2); // 假定 spc*512 == BSIZE
  int r = either_copyout(user, dst, bp->data + off_in_clus, n);
  brelse(bp);
  return r < 0 ? -1 : n;
}

static int
fat_write_cluster(struct fat_fs *fs, uint clus, int user, uint64 src, uint off_in_clus, uint n)
{
  if(off_in_clus + n > fs->spc * fs->bps)
    return -1;
  uint sector = clus2sector(fs, clus);
  struct buf *bp = bread(fs->dev, sector / 2);
  if(either_copyin(bp->data + off_in_clus, user, src, n) < 0){
    brelse(bp);
    return -1;
  }
  bwrite(bp);
  brelse(bp);
  return n;
}

// 遍历 cluster 链到达 offset 所在 cluster
static int
fat_advance(struct fat_fs *fs, uint start, uint off_bytes, uint *clus_out, uint *off_out)
{
  if(start == 0) //史方荣改的：空文件没有簇
    return -1;
  uint clus = start;
  uint bytes_per_clus = fs->spc * fs->bps;
  uint skip = off_bytes / bytes_per_clus;
  uint off = off_bytes % bytes_per_clus;
  for(uint i = 0; i < skip; i++){
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      return -1;
    clus = next;
  }
  *clus_out = clus;
  *off_out = off;
  return 0;
}

// 分配一个空闲簇并置为 EOC
static int
fat_alloc(struct fat_fs *fs, uint *clus_out)
{
  uint total_sectors = fs->bpb.total32 ? fs->bpb.total32 : fs->bpb.total16;
  uint data_sectors = total_sectors - fs->bpb.reserved - fs->bpb.fats * (fs->bpb.fat_size16 ? fs->bpb.fat_size16 : fs->bpb.fat_size32);
  uint max_clus = data_sectors / fs->spc + 2;
  uint start = (fs->next_free >= 2 && fs->next_free < max_clus) ? fs->next_free : 2;
  for(uint iter = 0; iter < max_clus - 2; iter++){
    uint cl = 2 + ((start - 2 + iter) % (max_clus - 2));
    if(fat_get(fs, cl) == 0){
      if(fat_set(fs, cl, FAT_EOC) < 0)
        return -1;
      // 清零数据簇
      uint sector = clus2sector(fs, cl);
      struct buf *bp = bread(fs->dev, sector / 2);
      memset(bp->data, 0, BSIZE);
      bwrite(bp);
      brelse(bp);
      *clus_out = cl;
      fs->next_free = cl + 1;
      if(fs->free_count != 0xFFFFFFFF && fs->free_count > 0)
        fs->free_count--;
      fat_update_fsinfo(fs);
      return 0;
    }
  }
  fs->next_free = 2;
  fs->free_count = 0;
  fat_update_fsinfo(fs);
  return -1;
}

static void
fat_free_chain(struct fat_fs *fs, uint clus)
{
  int freed = 0;
  while(clus >= 2 && clus < FAT_EOC){
    uint next = fat_get(fs, clus);
    fat_set(fs, clus, 0);
    if(fs->free_count != 0xFFFFFFFF)
      fs->free_count++;
    if(clus < fs->next_free)
      fs->next_free = clus;
    freed = 1;
    if(next >= FAT_EOC)
      break;
    clus = next;
  }
  if(freed)
    fat_update_fsinfo(fs);
}

// 更新目录项中的 size（和起始簇） //史方荣改的
static int
fat_update_dirent(struct fat_node *fn)
{
  if(fn->dir_cluster == 0 && fn->dir_offset == 0)
    return 0; // 根目录或无效
  struct fat_fs *fs = fn->fs;
  uint clus, off_in;
  if(fat_advance(fs, fn->dir_cluster, fn->dir_offset, &clus, &off_in) < 0)
    return -1;
  struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
  struct fat_dirent *de = (struct fat_dirent *)(bp->data + off_in);
  de->fst_clus_lo = fn->first_cluster & 0xFFFF;
  de->fst_clus_hi = fn->first_cluster >> 16;
  de->file_size = fn->size;
  bwrite(bp);
  brelse(bp);
  return 0;
}

// 史方荣改的：从用户名字生成短文件名（仅支持 8.3，大写）
static int
fat_make_short_name(const char *name, uchar out[11])
{
  memset(out, ' ', 11);
  int i = 0, j = 0;
  // 主名
  while(name[i] && name[i] != '.'){
    char c = name[i++];
    if(c == '/' || c == ' ' || j >= 8)
      return -1;
    if(c >= 'a' && c <= 'z') c -= 32;
    out[j++] = c;
  }
  if(name[i] == '.'){
    i++;
    int k = 8;
    while(name[i]){
      char c = name[i++];
      if(c == '/' || c == ' ' || k >= 11)
        return -1;
      if(c >= 'a' && c <= 'z') c -= 32;
      out[k++] = c;
    }
  }
  if(out[0] == 0xE5) // FAT 特殊值，简单拒绝
    return -1;
  return 0;
}

// 史方荣改的：目录中是否已有相同短名
static int
fat_short_exists(struct fat_node *dn, uchar sname[11])
{
  struct fat_fs *fs = dn->fs;
  uint clus = dn->first_cluster;
  uint bpc = fs->spc * fs->bps;
  while(1){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    int entries = bpc / sizeof(*de);
    for(int i = 0; i < entries; i++, de++){
      if(de->name[0] == 0x00){
        brelse(bp);
        return 0;
      }
      if(de->name[0] == 0xE5) continue;
      if((de->attr & 0x0F) == FAT_ATTR_LFN) continue;
      if(memcmp(de->name, sname, 11) == 0){
        brelse(bp);
        return 1;
      }
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      break;
    clus = next;
  }
  return 0;
}

// 史方荣改的：为长名生成唯一短名（简易 ~1 算法）
static int
fat_make_unique_short(struct fat_node *dn, const char *name, uchar out[11])
{
  // 基础部分：取主名前 6 个合法字符，扩展取 3 个
  memset(out, ' ', 11);
  int i = 0, j = 0;
  while(name[i] && name[i] != '.' && j < 6){
    char c = name[i++];
    if(c == '/' || c == ' ')
      c = '_';
    if(c >= 'a' && c <= 'z') c -= 32;
    out[j++] = c;
  }
  // 取扩展
  const char *dot = strchr_local(name, '.');
  if(dot){
    dot++;
    int k = 8;
    while(*dot && k < 11){
      char c = *dot++;
      if(c == '/' || c == ' ')
        c = '_';
      if(c >= 'a' && c <= 'z') c -= 32;
      out[k++] = c;
    }
  }
  for(int n = 1; n < 100; n++){
    // 在主名尾部填 ~n
    uchar tmp[11];
    memmove(tmp, out, 11);
    tmp[6] = '~';
    tmp[7] = '0' + (n % 10);
    if(n >= 10)
      tmp[5] = '0' + (n / 10);
    if(!fat_short_exists(dn, tmp)){
      memmove(out, tmp, 11);
      return 0;
    }
  }
  return -1;
}

// 史方荣改的：短名校验和（用于 LFN）
static uchar
fat_short_checksum(const uchar shortname[11])
{
  uchar sum = 0;
  for(int i = 0; i < 11; i++){
    sum = ((sum & 1) ? 0x80 : 0) + (sum >> 1) + shortname[i];
  }
  return sum;
}

// 史方荣改的：找到目录中连续 need 个空槽，必要时扩展目录簇
static int
fat_dir_find_slots(struct fat_node *dn, int need, uint *clus_out, uint *off_out)
{
  struct fat_fs *fs = dn->fs;
  uint clus = dn->first_cluster;
  uint bpc = fs->spc * fs->bps;
  uint off_base = 0;
  int run = 0;
  uint run_start_off = 0;
  uint run_start_clus = clus;
  while(1){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    int entries = bpc / sizeof(*de);
    for(int i = 0; i < entries; i++, de++){
      if(de->name[0] == 0x00){
        // 剩余的都可视为空
        int rest = entries - i;
        if(rest >= need){
          run_start_off = off_base + i * sizeof(*de);
          run_start_clus = clus;
          brelse(bp);
          *clus_out = run_start_clus;
          *off_out = run_start_off;
          if(dn->size < run_start_off + need * sizeof(*de))
            dn->size = run_start_off + need * sizeof(*de);
          fat_update_dirent(dn);
          return 0;
        }
      }
      if(de->name[0] == 0x00 || de->name[0] == 0xE5){
        if(run == 0){
          run_start_off = off_base + i * sizeof(*de);
          run_start_clus = clus;
        }
        run++;
        if(run >= need){
          brelse(bp);
          *clus_out = run_start_clus;
          *off_out = run_start_off;
          if(dn->size < run_start_off + need * sizeof(*de))
            dn->size = run_start_off + need * sizeof(*de);
          fat_update_dirent(dn);
          return 0;
        }
      } else {
        run = 0;
      }
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC){
      // 扩展新簇，并直接使用其开头
      uint newc;
      if(fat_alloc(fs, &newc) < 0)
        return -1;
      fat_set(fs, clus, newc);
      *clus_out = newc;
      *off_out = off_base + bpc;
      dn->size = *off_out + need * sizeof(struct fat_dirent);
      fat_update_dirent(dn);
      return 0;
    }
    off_base += bpc;
    clus = next;
    run = 0;
  }
}

// 史方荣改的：确保文件长度扩展到 newsize（仅扩展，不收缩）
static int
fat_grow(struct fat_node *fn, uint newsize)
{
  if(newsize <= fn->size){
    fn->size = newsize;
    return fat_update_dirent(fn);
  }
  struct fat_fs *fs = fn->fs;
  uint bpc = fs->spc * fs->bps;
  uint need = (newsize + bpc - 1) / bpc;
  uint clus;
  if(fn->first_cluster == 0){
    if(fat_alloc(fs, &fn->first_cluster) < 0)
      return -1;
    clus = fn->first_cluster;
    need--;
  } else {
    clus = fn->first_cluster;
  }
  uint have = 1;
  while(1){
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      break;
    clus = next;
    have++;
  }
  while(have < need){
    uint newc;
    if(fat_alloc(fs, &newc) < 0)
      return -1;
    fat_set(fs, clus, newc);
    clus = newc;
    have++;
  }
  fat_set(fs, clus, FAT_EOC);
  fn->size = newsize;
  return fat_update_dirent(fn);
}

// 史方荣改的：截断文件到 newsize（可收缩）
static int
fat_truncate_file(struct fat_node *fn, uint newsize)
{
  struct fat_fs *fs = fn->fs;
  if(newsize == 0){
    if(fn->first_cluster)
      fat_free_chain(fs, fn->first_cluster);
    fn->first_cluster = 0;
    fn->size = 0;
    return fat_update_dirent(fn);
  }
  if(fn->first_cluster == 0)
    return -1;
  uint bpc = fs->spc * fs->bps;
  uint clus, off_in;
  if(newsize > fn->size){
    return fat_grow(fn, newsize);
  }
  if(fat_advance(fs, fn->first_cluster, newsize - 1, &clus, &off_in) < 0)
    return -1;
  uint next = fat_get(fs, clus);
  if(next < FAT_EOC)
    fat_free_chain(fs, next);
  fat_set(fs, clus, FAT_EOC);
  // 简单清零该簇中截断后的部分
  struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
  memset(bp->data + off_in + 1, 0, bpc - (off_in + 1));
  bwrite(bp);
  brelse(bp);
  fn->size = newsize;
  return fat_update_dirent(fn);
}

static int
fat_lookup(struct vnode *d, const char *name, struct vnode **out)
{
  struct fat_node *dn = (struct fat_node *)d->priv;
  struct fat_fs *fs = dn->fs;
  if(dn->first_cluster == 0){
    // 防御性修正：某些节点若意外丢失簇号，回退到根簇
    dn->first_cluster = fs->bpb.root_cluster;
    if(myproc() && myproc()->pid == 1)
      printf("fat_lookup: first_cluster reset to root for name=%s dev=%d\n", name, fs->dev);
  }
  uint clus = dn->first_cluster;
  uint bytes_per_clus = fs->spc * fs->bps;
  uint off_base = 0; //史方荣改的：记录目录偏移
  char lfn_buf[256]; //史方荣改的：暂存长文件名
  int lfn_present = 0;
  memset(lfn_buf, 0, sizeof(lfn_buf));
  // 无法直接拿 myproc，这里仅用于调试可设为 0
  // 史方荣改的：处理 "." 和 ".." 特例，FAT 目录不一定存这两项
  if(name[0] == '.' && name[1] == '\0'){
    vref(d);
    *out = d;
    return 0;
  }
  if(name[0] == '.' && name[1] == '.' && name[2] == '\0'){
    vref(d);
    *out = d;
    return 0;
  }
  char shortname[11];
  memset(shortname, ' ', sizeof(shortname));

  int namelen = strlen(name);
  int i = 0, j = 0;
  while(i < namelen && j < 11){
    char c = name[i++];
    if(c == '.'){
      j = 8;
      continue;
    }
    if(c >= 'a' && c <= 'z') c -= 32;
    shortname[j++] = c;
  }

  while(1){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    int entries = bytes_per_clus / sizeof(struct fat_dirent);
    for(int idx = 0; idx < entries; idx++, de++){
      if(de->name[0] == 0x00){
        if(myproc() && myproc()->pid == 1)
          printf("fat_lookup: not found name=%s at cluster %d off %lu\n", name, clus, (uint64)(off_base + idx * sizeof(*de)));
        brelse(bp);
        return -1;
      }
      if(de->name[0] == 0xE5){ lfn_present = 0; continue; }
      if((de->attr & 0x0F) == FAT_ATTR_LFN){ //史方荣改的：长文件名条目
        struct fat_lfn *lfn = (struct fat_lfn *)de;
        int seq = lfn->seq & 0x1F;
        int start = (seq - 1) * 13;
        if(lfn->seq & 0x40){ // 开始新的 LFN 链
          memset(lfn_buf, 0, sizeof(lfn_buf));
          lfn_present = 1;
        }
        ushort n1[5], n2[6], n3[2]; // 避免对 packed 成员直接取址 //史方荣改的
        memmove(n1, lfn->name1, sizeof(n1));
        memmove(n2, lfn->name2, sizeof(n2));
        memmove(n3, lfn->name3, sizeof(n3));
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+0, n1, 5);
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+5, n2, 6);
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+11, n3, 2);
        continue;
      }
      if(de->attr & 0x08) continue; // volume label
      int match = 0;
      if(lfn_present && lfn_buf[0]){
        if(strncmp(lfn_buf, name, sizeof(lfn_buf)) == 0)
          match = 1;
      }
      if(!match && memcmp(de->name, shortname, 11) == 0)
        match = 1;
      lfn_present = 0; // 任何情况都清除
      if(match){
        uint cl = ((uint)de->fst_clus_hi << 16) | de->fst_clus_lo;
        struct fat_node *nn = (struct fat_node *)kalloc();
        memset(nn, 0, sizeof(*nn));
        nn->fs = fs;
        nn->first_cluster = cl;
        nn->size = de->file_size;
        nn->attr = de->attr;
        nn->dir_cluster = dn->first_cluster; //史方荣改的：记录父目录簇
        nn->dir_offset = off_base + idx * sizeof(*de); //史方荣改的：记录偏移
        struct vnode *v = vget(&fat_ops, nn, (de->attr & FAT_ATTR_DIR) ? T_DIR : T_FILE, fs->dev);
        if(v == 0) panic("fat vget");
        brelse(bp);
        *out = v;
        return 0;
      }
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      break;
    clus = next;
    off_base += bytes_per_clus;
  }
  if(myproc() && myproc()->pid == 1)
    printf("fat_lookup: not found name=%s startclus=%d\n", name, dn->first_cluster);
  return -1;
}

static int
fat_readat(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  struct fat_fs *fs = fn->fs;
  if(fn->first_cluster == 0 || fn->size == 0) //史方荣改的：空文件直接返回
    return 0;
  if(off >= fn->size)
    return 0;
  if(off + n > fn->size)
    n = fn->size - off;

  uint done = 0;
  uint clus, off_in;
  if(fat_advance(fs, fn->first_cluster, off, &clus, &off_in) < 0)
    return -1;
  while(done < n){
    uint tocopy = fs->spc * fs->bps - off_in;
    if(tocopy > n - done)
      tocopy = n - done;
    if(fat_read_cluster(fs, clus, user, dst + done, off_in, tocopy) < 0)
      return -1;
    done += tocopy;
    off_in = 0;
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC && done < n)
      break;
    clus = next;
  }
  return done;
}

// 史方荣改的：FAT 写路径实现
static int
fat_writeat(struct vnode *v, int user, uint64 src, uint off, uint n)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  if(fn->attr & FAT_ATTR_DIR)
    return -1;
  uint end = off + n;
  if(end > fn->size){
    if(fat_grow(fn, end) < 0)
      return -1;
  }
  struct fat_fs *fs = fn->fs;
  uint done = 0;
  uint clus, off_in;
  if(fat_advance(fs, fn->first_cluster, off, &clus, &off_in) < 0)
    return -1;
  while(done < n){
    uint tocopy = fs->spc * fs->bps - off_in;
    if(tocopy > n - done)
      tocopy = n - done;
    if(fat_write_cluster(fs, clus, user, src + done, off_in, tocopy) < 0)
      return -1;
    done += tocopy;
    off_in = 0;
    if(done < n){
      uint next = fat_get(fs, clus);
      if(next >= FAT_EOC)
        return -1;
      clus = next;
    }
  }
  return done;
}

// 史方荣改的：判断目录是否为空（忽略 . ..）
static int
fat_is_dir_empty(struct fat_fs *fs, uint first_cluster)
{
  uint clus = first_cluster;
  uint bpc = fs->spc * fs->bps;
  while(clus){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    int entries = bpc / sizeof(*de);
    for(int i = 0; i < entries; i++, de++){
      if(de->name[0] == 0x00){
        brelse(bp);
        return 1;
      }
      if(de->name[0] == 0xE5) continue;
      if((de->attr & 0x0F) == 0x0F) continue;
      if(de->attr & 0x08) continue;
      char nm[DIRSIZ];
      fat_format_name(de->name, nm);
      if(nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0)))
        continue;
      brelse(bp);
      return 0;
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      break;
    clus = next;
  }
  return 1;
}

static int
fat_readdir(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  struct fat_fs *fs = fn->fs;
  struct dirent de;
  if(n < sizeof(de))
    return -1;

  // 合成 "." 和 ".."
  uint idx = off / sizeof(de);
  if(idx == 0){
    memset(&de, 0, sizeof(de));
    de.inum = 1;
    de.name[0] = '.';
    if(either_copyout(user, dst, &de, sizeof(de)) < 0)
      return -1;
    return sizeof(de);
  }
  if(idx == 1){
    memset(&de, 0, sizeof(de));
    de.inum = 1;
    de.name[0] = '.';
    de.name[1] = '.';
    if(either_copyout(user, dst, &de, sizeof(de)) < 0)
      return -1;
    return sizeof(de);
  }
  idx -= 2;

  uint clus = fn->first_cluster;
  uint count = 0;
  char lfn_buf[256]; //史方荣改的：暂存 LFN
  int lfn_present = 0;
  memset(lfn_buf, 0, sizeof(lfn_buf));
  while(1){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *fde = (struct fat_dirent *)bp->data;
    int entries = (fs->spc * fs->bps) / sizeof(struct fat_dirent);
    for(int i = 0; i < entries; i++, fde++){
      if(fde->name[0] == 0x00){
        brelse(bp);
        return 0; // 结束
      }
      if(fde->name[0] == 0xE5){ lfn_present = 0; continue; }          // 已删除
      if((fde->attr & 0x0F) == FAT_ATTR_LFN){     // 史方荣改的：收集长文件名
        struct fat_lfn *lfn = (struct fat_lfn *)fde;
        int seq = lfn->seq & 0x1F;
        int start = (seq - 1) * 13;
        if(lfn->seq & 0x40){
          memset(lfn_buf, 0, sizeof(lfn_buf));
          lfn_present = 1;
        }
        ushort n1[5], n2[6], n3[2]; // 避免对 packed 成员直接取址 //史方荣改的
        memmove(n1, lfn->name1, sizeof(n1));
        memmove(n2, lfn->name2, sizeof(n2));
        memmove(n3, lfn->name3, sizeof(n3));
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+0, n1, 5);
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+5, n2, 6);
        fat_lfn_copy(lfn_buf, sizeof(lfn_buf), start+11, n3, 2);
        continue;
      }
      if(fde->attr & 0x08) continue;              // 卷标
      if(count == idx){
        memset(&de, 0, sizeof(de));
        uint cl = ((uint)fde->fst_clus_hi << 16) | fde->fst_clus_lo;
        de.inum = cl & 0xFFFF; // 简单使用簇号低 16 位
        if(lfn_present && lfn_buf[0]){
          strncpy(de.name, lfn_buf, DIRSIZ);
          de.name[DIRSIZ-1] = 0;
        } else {
          fat_format_name(fde->name, de.name);
        }
        brelse(bp);
        lfn_present = 0;
        if(either_copyout(user, dst, &de, sizeof(de)) < 0)
          return -1;
        return sizeof(de);
      }
      count++;
      lfn_present = 0;
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      return 0;
    clus = next;
  }
}

// 史方荣改的：创建文件/目录
static int
fat_create(struct vnode *d, const char *name, short type, short major, short minor, struct vnode **out)
{
  struct fat_node *dn = (struct fat_node *)d->priv;
  struct fat_fs *fs = dn->fs;
  (void)major; (void)minor; //史方荣改的：FAT32 暂不支持设备特性
  if(type != T_FILE && type != T_DIR)
    return -1;
  uchar sname[11];
  int namelen = strlen(name);
  int need_lfn = (namelen > 12 || fat_make_short_name(name, sname) < 0);
  if(need_lfn){
    if(fat_make_unique_short(dn, name, sname) < 0)
      return -1;
  } else {
    if(fat_short_exists(dn, sname))
      if(fat_make_unique_short(dn, name, sname) < 0)
        return -1;
  }
  // 检查是否已存在
  struct vnode *tmp;
  if(fat_lookup(d, name, &tmp) == 0){
    vput(tmp);
    return -1;
  }
  // 计算需要的目录项数（LFN + 短名）
  int lfn_entries = need_lfn ? ((namelen + 12) / 13) : 0; // 每个 LFN 13 字符
  int need = lfn_entries + 1;
  uint slot_clus, slot_off;
  if(fat_dir_find_slots(dn, need, &slot_clus, &slot_off) < 0)
    return -1;
  // 写入 LFN 条目（如果需要）
  uchar checksum = fat_short_checksum(sname);
  uint bpc = fs->spc * fs->bps;
  for(int e = 0; e < lfn_entries; e++){
    int seq = lfn_entries - e;
    int start = (seq - 1) * 13;
    struct fat_lfn lfn;
    memset(&lfn, 0xFF, sizeof(lfn));
    lfn.seq = seq;
    if(e == 0)
      lfn.seq |= 0x40; // 最后一个（在目录中最前）
    lfn.attr = FAT_ATTR_LFN;
    lfn.type = 0;
    lfn.checksum = checksum;
    lfn.zero = 0;
    // 填充 UTF-16LE
    for(int i = 0; i < 13; i++){
      int pos = start + i;
      ushort w = 0xFFFF;
      if(pos < namelen){
        w = (uchar)name[pos];
      } else if(pos == namelen){
        w = 0x0000;
      }
      if(i < 5) lfn.name1[i] = w;
      else if(i < 11) lfn.name2[i-5] = w;
      else lfn.name3[i-11] = w;
    }
    uint abs_off = slot_off + e * sizeof(struct fat_dirent);
    uint cl = slot_clus;
    uint off_in = abs_off % bpc;
    while(abs_off >= bpc){
      cl = fat_get(fs, cl);
      abs_off -= bpc;
    }
    struct buf *bp = bread(fs->dev, clus2sector(fs, cl) / 2);
    memmove(bp->data + off_in, &lfn, sizeof(lfn));
    bwrite(bp);
    brelse(bp);
  }
  uint first = 0;
  if(type == T_DIR){
    if(fat_alloc(fs, &first) < 0)
      return -1;
    // 初始化 . 和 ..
    struct buf *bp = bread(fs->dev, clus2sector(fs, first) / 2);
    memset(bp->data, 0, BSIZE);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    memset(de, ' ', 11);
    de->name[0] = '.';
    de->attr = FAT_ATTR_DIR;
    de->fst_clus_lo = first & 0xFFFF;
    de->fst_clus_hi = first >> 16;
    de++;
    memset(de, ' ', 11);
    de->name[0] = '.';
    de->name[1] = '.';
    de->attr = FAT_ATTR_DIR;
    de->fst_clus_lo = dn->first_cluster & 0xFFFF;
    de->fst_clus_hi = dn->first_cluster >> 16;
    bwrite(bp);
    brelse(bp);
  }
  struct buf *bp = bread(fs->dev, clus2sector(fs, slot_clus) / 2);
  uint off_in = (slot_off + lfn_entries * sizeof(struct fat_dirent)) % (fs->spc * fs->bps);
  struct fat_dirent *de = (struct fat_dirent *)(bp->data + off_in);
  memset(de, 0, sizeof(*de));
  memmove(de->name, sname, 11);
  de->attr = (type == T_DIR) ? FAT_ATTR_DIR : 0x20;
  de->fst_clus_lo = first & 0xFFFF;
  de->fst_clus_hi = first >> 16;
  de->file_size = 0;
  bwrite(bp);
  brelse(bp);
  struct fat_node *nn = (struct fat_node *)kalloc();
  memset(nn, 0, sizeof(*nn));
  nn->fs = fs;
  nn->first_cluster = first;
  nn->size = 0;
  nn->attr = de->attr;
  nn->dir_cluster = dn->first_cluster;
  nn->dir_offset = slot_off;
  struct vnode *v = vget(&fat_ops, nn, type, fs->dev);
  if(v == 0){
    kfree(nn);
    return -1;
  }
  *out = v;
  return 0;
}

// 史方荣改的：截断接口
static int
fat_truncate_vop(struct vnode *v, uint newsize)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  if(fn->attr & FAT_ATTR_DIR)
    return -1;
  return fat_truncate_file(fn, newsize);
}

// 史方荣改的：删除目录项
static int
fat_unlink(struct vnode *d, const char *name)
{
  struct fat_node *dn = (struct fat_node *)d->priv;
  struct fat_fs *fs = dn->fs;
  uint clus = dn->first_cluster;
  uint bpc = fs->spc * fs->bps;
  uint off_base = 0;
  if(name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) //史方荣改的：保护 . 与 ..
    return -1;
  while(1){
    struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
    struct fat_dirent *de = (struct fat_dirent *)bp->data;
    int entries = bpc / sizeof(*de);
    for(int i = 0; i < entries; i++, de++){
      if(de->name[0] == 0x00){
        brelse(bp);
        return -1;
      }
      if(de->name[0] == 0xE5) continue;
      if((de->attr & 0x0F) == 0x0F) continue;
      if(de->attr & 0x08) continue;
      char nm[DIRSIZ];
      fat_format_name(de->name, nm);
      if(namecmp(nm, (char*)name) == 0){
        uint target_cluster = ((uint)de->fst_clus_hi << 16) | de->fst_clus_lo;
        if(de->attr & FAT_ATTR_DIR){
          if(!fat_is_dir_empty(fs, target_cluster)){
            brelse(bp);
            return -1;
          }
        }
        de->name[0] = 0xE5; // 标记删除
        bwrite(bp);
        brelse(bp);
        // 清理前面的 LFN 条目
        int back = i - 1;
        uint off_back = i * sizeof(*de);
        struct buf *bp2 = bp;
        uint cl_back = clus;
        while(back >= 0){
          if(back < 0){
            brelse(bp2);
            break;
          }
          if(off_back < sizeof(*de)){
            // 需要回到前一个簇
            uint prev = dn->first_cluster;
            uint bpc = fs->spc * fs->bps;
            uint seek = off_base + back * sizeof(*de);
            uint skip = seek / bpc;
            for(uint s = 0; s < skip; s++)
              prev = fat_get(fs, prev);
            cl_back = prev;
            if(bp2 != bp)
              brelse(bp2);
            bp2 = bread(fs->dev, clus2sector(fs, cl_back) / 2);
            off_back = seek % bpc;
          } else {
            off_back -= sizeof(*de);
          }
          struct fat_dirent *deback = (struct fat_dirent *)(bp2->data + off_back);
          if((deback->attr & 0x0F) != FAT_ATTR_LFN)
            break;
          deback->name[0] = 0xE5;
          bwrite(bp2);
          back--;
        }
        if(bp2 != bp)
          brelse(bp2);
        if(target_cluster)
          fat_free_chain(fs, target_cluster);
        return 0;
      }
    }
    brelse(bp);
    uint next = fat_get(fs, clus);
    if(next >= FAT_EOC)
      return -1;
    clus = next;
    off_base += bpc;
  }
}

static void
fat_getattr(struct vnode *v, struct stat *st)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  memset(st, 0, sizeof(*st));
  st->type = (fn->attr & FAT_ATTR_DIR) ? T_DIR : T_FILE;
  st->nlink = 1; //史方荣改的
  st->size = fn->size;
  st->dev = fn->fs->dev;
  st->major = 0; //史方荣改的
  st->minor = 0; //史方荣改的
}

static void
fat_put(struct vnode *v)
{
  kfree(v->priv);
}

static struct vops fat_ops = {
  .lookup   = fat_lookup,
  .create   = fat_create,  //史方荣改的：支持创建
  .readat   = fat_readat,
  .writeat  = fat_writeat, //史方荣改的：支持写
  .readdir  = fat_readdir,
  .truncate = fat_truncate_vop, //史方荣改的：支持截断
  .unlink   = fat_unlink,       //史方荣改的：支持删除
  .getattr  = fat_getattr,
  .put      = fat_put,
};

int
fat32_mount(int dev, struct vnode **root_out)
{
  struct buf *bp = bread(dev, 0);
  struct fat_bpb *bpb = (struct fat_bpb *)bp->data;

  if(bpb->bytes_per_sector != 512)
    goto bad;
  if(bpb->sectors_per_cluster != 2)
    goto bad;
  if(bpb->fat_size16 != 0 && bpb->fat_size32 == 0)
    goto bad;

  memset(&fat, 0, sizeof(fat));
  fat.dev = dev;
  memmove(&fat.bpb, bpb, sizeof(*bpb));
  fat.spc = bpb->sectors_per_cluster;
  fat.bps = bpb->bytes_per_sector;
  fat.fat_start = bpb->reserved;
  uint fatsz = (bpb->fat_size16 != 0) ? bpb->fat_size16 : bpb->fat_size32;
  fat.data_start = fat.fat_start + fatsz * bpb->fats;
  fat.fsinfo_sector = bpb->fsinfo;
  brelse(bp);

  // 读取 FSInfo（必须在释放 boot block 后，否则同一 block 会死锁）
  uint fsiblock = fat.fsinfo_sector / (BSIZE / 512);
  uint fsioff = (fat.fsinfo_sector % (BSIZE / 512)) * 512;
  struct buf *fip = bread(dev, fsiblock);
  struct fat_fsinfo *fi = (struct fat_fsinfo *)(fip->data + fsioff);
  if(fi->lead_sig == 0x41615252 && fi->struc_sig == 0x61417272){
    fat.free_count = fi->free_count;
    fat.next_free = fi->next_free;
  } else {
    fat.free_count = 0xFFFFFFFF;
    fat.next_free = 2;
  }
  brelse(fip);
  // 若 FSInfo 不可信，重扫 FAT 估算 free/next，并写回
  if(fat.free_count == 0xFFFFFFFF || fat.next_free == 0){
    fat_recount_free(&fat);
    fat_update_fsinfo(&fat);
  }

  struct fat_node *root = (struct fat_node *)kalloc();
  memset(root, 0, sizeof(*root));
  root->fs = &fat;
  root->first_cluster = bpb->root_cluster;
  root->attr = FAT_ATTR_DIR;
  struct vnode *v = vget(&fat_ops, root, T_DIR, dev);
  if(v == 0)
    panic("fat root");
  *root_out = v;
  return 0;
bad:
  brelse(bp);
  return -1;
}

uint
fat32_root_cluster(void)
{
  return fat.bpb.root_cluster;
}
