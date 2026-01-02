// FAT32 只读驱动 //史方荣改的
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
#include "fat32.h"

#define FAT_ATTR_DIR 0x10
#define FAT_EOC 0x0fffffff

struct fat_fs {
  int dev;
  struct fat_bpb bpb;
  uint fat_start;       // 扇区号
  uint data_start;      // 扇区号
  uint spc;             // sectors per cluster
  uint bps;             // bytes per sector
};

struct fat_node {
  struct fat_fs *fs;
  uint first_cluster;
  uint size;
  uchar attr;
};

// 前向声明全局 vops //史方荣改的
static struct vops fat_ops;

static struct fat_fs fat;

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
  uint idx = off % fs->bps;

  struct buf *bp = bread(fs->dev, sector / 2);
  uint val = *(uint*)(bp->data + idx);
  brelse(bp);
  return val & 0x0fffffff;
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

// 遍历 cluster 链到达 offset 所在 cluster
static int
fat_advance(struct fat_fs *fs, uint start, uint off_bytes, uint *clus_out, uint *off_out)
{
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

static int
fat_lookup(struct vnode *d, const char *name, struct vnode **out)
{
  struct fat_node *dn = (struct fat_node *)d->priv;
  struct fat_fs *fs = dn->fs;
  uint clus = dn->first_cluster;
  uint bytes_per_clus = fs->spc * fs->bps;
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
        brelse(bp);
        return -1;
      }
      if(de->name[0] == 0xE5) continue;
      if(de->attr & 0x08) continue; // volume label
      if(memcmp(de->name, shortname, 11) == 0){
        uint cl = ((uint)de->fst_clus_hi << 16) | de->fst_clus_lo;
        struct fat_node *nn = (struct fat_node *)kalloc();
        memset(nn, 0, sizeof(*nn));
        nn->fs = fs;
        nn->first_cluster = cl;
        nn->size = de->file_size;
        nn->attr = de->attr;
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
      return -1;
    clus = next;
  }
}

static int
fat_readat(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  struct fat_node *fn = (struct fat_node *)v->priv;
  struct fat_fs *fs = fn->fs;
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

static int
fat_readdir(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  // 简单把目录原始 dirent 传给用户；用户态需要按 FAT 短名解析
  struct fat_node *fn = (struct fat_node *)v->priv;
  struct fat_fs *fs = fn->fs;
  uint bytes_per_clus = fs->spc * fs->bps;

  uint clus, off_in;
  if(fat_advance(fs, fn->first_cluster, off, &clus, &off_in) < 0)
    return 0;
  uint tocopy = bytes_per_clus - off_in;
  if(tocopy > n) tocopy = n;

  struct buf *bp = bread(fs->dev, clus2sector(fs, clus) / 2);
  int r = either_copyout(user, dst, bp->data + off_in, tocopy);
  brelse(bp);
  if(r < 0) return -1;
  return tocopy;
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
  .create   = 0,          // 只读
  .readat   = fat_readat,
  .writeat  = 0,
  .readdir  = fat_readdir,
  .truncate = 0,
  .unlink   = 0,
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

  brelse(bp);

  struct fat_node *root = (struct fat_node *)kalloc();
  memset(root, 0, sizeof(*root));
  root->fs = &fat;
  root->first_cluster = bpb->root_cluster;
  root->attr = FAT_ATTR_DIR;
  struct vnode *v = vget(&fat_ops, root, T_DIR, dev);
  if(v == 0)
    panic("fat root");
  printf("fat32_mount: fat_ops getattr=%p\n", fat_ops.getattr); //史方荣改的：调试
  *root_out = v;
  return 0;
bad:
  brelse(bp);
  return -1;
}
