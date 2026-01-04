// xv6 原生 FS 的 VFS 适配层 //史方荣改的
#include "types.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
#include "file.h"
#include "fcntl.h"
#include "proc.h"
#include "vfs.h"
#include "pagecache.h"

// 史方荣改的：前向声明 sysfile.c 中的辅助函数
static int isdirempty_local(struct inode *dp); //史方荣改的：本地实现目录空检测
struct inode* iget(uint dev, uint inum); //史方荣改的：前向声明 iget

// 将现有 inode 包装为 vnode，提供 xv6fs 的 vops

static struct vnode *xv6_wrap(struct inode *ip);

static int
xv6_lookup(struct vnode *d, const char *name, struct vnode **out)
{
  struct inode *dp = (struct inode *)d->priv;
  struct inode *ip;

  ilock(dp);
  if(dp->type != T_DIR){
    iunlock(dp);
    return -1;
  }
  ip = dirlookup(dp, (char*)name, 0);
  iunlock(dp);
  if(ip == 0)
    return -1;
  *out = xv6_wrap(ip);
  return 0;
}

static int
xv6_create(struct vnode *d, const char *name, short type, short major, short minor, struct vnode **out)
{
  struct inode *dp = (struct inode *)d->priv;
  struct inode *ip;

  ilock(dp);
  if((ip = dirlookup(dp, (char*)name, 0)) != 0){
    iunlockput(dp);
    ilock(ip);
    if(ip->type == type){
      iunlock(ip);
      *out = xv6_wrap(ip);
      return 0;
    }
    iunlockput(ip);
    if(myproc()->pid == 1)
      printf("xv6_create: existing entry type mismatch name=%s type=%d iptype=%d\n", name, type, ip->type); //史方荣改的
    return -1;
  }

  if((ip = ialloc(dp->dev, type)) == 0){
    if(myproc()->pid == 1)
      printf("xv6_create: ialloc failed name=%s\n", name); //史方荣改的
    panic("xv6_create: ialloc");
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
  iupdate(ip);

  if(type == T_DIR){
    dp->nlink++;
    iupdate(dp);
    if(dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      panic("xv6_create dots");
  }

  if(dirlink(dp, (char*)name, ip->inum) < 0){
    if(myproc()->pid == 1)
      printf("xv6_create: dirlink failed name=%s\n", name); //史方荣改的
    panic("xv6_create: dirlink");
  }

  iunlockput(dp);
  iunlock(ip);
  *out = xv6_wrap(ip);
  return 0;
}

static int
xv6_readat(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  struct inode *ip = (struct inode *)v->priv;
  int r;
  ilock(ip);
  r = readi(ip, user, dst, off, n);
  iunlock(ip);
  return r;
}

static int
xv6_writeat(struct vnode *v, int user, uint64 src, uint off, uint n)
{
  struct inode *ip = (struct inode *)v->priv;
  int r;
  ilock(ip);
  r = writei(ip, user, src, off, n);
  iunlock(ip);
  return r;
}

static int
xv6_readdir(struct vnode *v, int user, uint64 dst, uint off, uint n)
{
  // 直接复用 readi
  return xv6_readat(v, user, dst, off, n);
}

static int
xv6_truncate(struct vnode *v, uint newsize)
{
  struct inode *ip = (struct inode *)v->priv;
  ilock(ip);
  itrunc(ip);
  ip->size = newsize;
  iupdate(ip);
  iunlock(ip);
  // 失效缓存，确保后续读取看到截断后的内容
  pagecache_invalidate(v);
  return 0;
}

static int
xv6_unlink(struct vnode *d, const char *name)
{
  struct inode *dp = (struct inode *)d->priv;
  struct inode *ip;
  struct dirent de;
  uint off; //史方荣改的：dirlookup 第三个参数是 uint*

  ilock(dp);
  if(dp->type != T_DIR){
    iunlock(dp);
    return -1;
  }
  // 拷贝自 sys_unlink
  if((ip = dirlookup(dp, (char*)name, &off)) == 0){
    iunlock(dp);
    return -1;
  }
  ilock(ip);

  if(ip->nlink < 1)
    panic("unlink: nlink < 1");
  if(ip->type == T_DIR && !isdirempty_local(ip)){ //史方荣改的：本地目录空检测
    iunlockput(ip);
    iunlockput(dp);
    return -1;
  }

  memset(&de, 0, sizeof(de));
  if(writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    panic("unlink: writei");
  if(ip->type == T_DIR){
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);

  return 0;
}

static void
xv6_getattr(struct vnode *v, struct stat *st)
{
  struct inode *ip = (struct inode *)v->priv;
  ilock(ip);
  stati(ip, st);
  iunlock(ip);
}

static void
xv6_put(struct vnode *v)
{
  struct inode *ip = (struct inode *)v->priv;
  iput(ip);
}

static struct vops xv6_ops = {
  .lookup   = xv6_lookup,
  .create   = xv6_create,
  .readat   = xv6_readat,
  .writeat  = xv6_writeat,
  .readdir  = xv6_readdir,
  .truncate = xv6_truncate,
  .unlink   = xv6_unlink,
  .getattr  = xv6_getattr,
  .put      = xv6_put,
};

static struct vnode*
xv6_wrap(struct inode *ip)
{
  // dirlookup/iget 已经增加过引用，这里不再额外增加，避免泄漏
  struct vnode *v = vget(&xv6_ops, ip, ip->type, ip->dev);
  if(v == 0)
    panic("xv6_wrap");
  return v;
}

// 提供给 fsinit 设置根 vnode
struct vnode*
xv6_mount_root(void)
{
  struct inode *ip = iget(ROOTDEV, ROOTINO);
  ilock(ip);  //史方荣改的：确保类型等元数据已加载
  iunlock(ip);
  return xv6_wrap(ip);
}

// 史方荣改的：本地实现目录是否为空（拷贝自 sysfile.c）
static int
isdirempty_local(struct inode *dp)
{
  int off;
  struct dirent de;

  for(off = 2*sizeof(de); off < dp->size; off += sizeof(de)){
    if(readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty_local: readi");
    if(de.inum != 0)
      return 0;
  }
  return 1;
}
