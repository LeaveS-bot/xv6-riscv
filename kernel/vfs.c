#include "types.h"
#include "param.h"
#include "riscv.h" //史方荣改的：引入 pagetable_t 等
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"    //史方荣改的：需 NDIRECT/结构定义
#include "file.h"
#include "stat.h"
#include "vfs.h" //史方荣改的：VFS 实现文件
#include "pagecache.h" //史方荣改的：用于回收缓存

#define NVNODE NINODE

static struct {
  struct spinlock lock;
  struct vnode *nodes;
} vcache;

struct vnode *vfs_root;

void
vfs_init(void)
{
  initlock(&vcache.lock, "vcache");
  int bytes = sizeof(struct vnode) * NVNODE;
  int order = 0;
  while(((1 << order) * PGSIZE) < bytes)
    order++;
  vcache.nodes = alloc_pages(order);
  if(vcache.nodes == 0)
    panic("vcache alloc");
  for(int i = 0; i < NVNODE; i++){
    vcache.nodes[i].ref = 0;
    initsleeplock(&vcache.nodes[i].lock, "vnode");
  }
  vfs_root = 0;
}

void
vfs_set_root(struct vnode *v)
{
  // 持有一份全局引用，避免无人引用时被回收
  if(v)
    vref(v);
  if(vfs_root)
    vput(vfs_root);
  vfs_root = v;
}

static struct vnode*
valloc(void)
{
  struct vnode *v = 0;
  acquire(&vcache.lock);
  for(int i = 0; i < NVNODE; i++){
    if(vcache.nodes[i].ref == 0){
      vcache.nodes[i].ref = 1;
      v = &vcache.nodes[i];
      break;
    }
  }
  release(&vcache.lock);
  return v;
}

struct vnode*
vget(struct vops *ops, void *priv, int type, int dev)
{
  struct vnode *v = valloc();
  if(v == 0)
    return 0;
  v->ops = ops;
  v->priv = priv;
  v->type = type;
  v->dev = dev;
  return v;
}

void
vref(struct vnode *v)
{
  acquire(&vcache.lock);
  v->ref++;
  release(&vcache.lock);
}

void
vput(struct vnode *v)
{
  int do_put = 0;
  acquire(&vcache.lock);
  if(v->ref < 1)
    panic("vput");
  v->ref--;
  if(v->ref == 0)
    do_put = 1;
  release(&vcache.lock);
  if(do_put){
    pagecache_invalidate(v); //史方荣改的：回收该 vnode 的缓存
    if(v->ops && v->ops->put)
      v->ops->put(v);
  }
}

void
vlock(struct vnode *v)
{
  acquiresleep(&v->lock);
}

void
vunlock(struct vnode *v)
{
  releasesleep(&v->lock);
}

static char*
skip_elem(char *path, char *name)
{
  while(*path == '/')
    path++;
  if(*path == 0)
    return 0;
  char *s = path;
  int len = 0;
  while(*path != '/' && *path != 0){
    path++;
    len++;
  }
  if(len >= DIRSIZ)
    memmove(name, s, DIRSIZ);
  else {
    memmove(name, s, len);
    name[len] = 0;
  }
  while(*path == '/')
    path++;
  return path;
}

// VFS 版路径解析；返回 0 成功
int
vfs_namex(char *path, int nameiparent, char *name, struct vnode **out)
{
  struct vnode *v, *next;

  if(*path == '/'){
    v = vfs_root;
    if(v == 0) {
      if(myproc()->pid == 1)
        printf("vfs_namex: no vfs_root path=%s\n", path); //史方荣改的
      return -1;
    }
    vref(v);
  } else {
    v = myproc()->cwd;
    if(v == 0) {
      if(myproc()->pid == 1)
        printf("vfs_namex: no cwd path=%s\n", path); //史方荣改的
      return -1;
    }
    vref(v);
  }

  while((path = skip_elem(path, name)) != 0){
    vlock(v);
    if(v->type != T_DIR){
      vunlock(v);
      vput(v);
      if(myproc()->pid == 1)
        printf("vfs_namex: not dir type=%d path=%s\n", v->type, path); //史方荣改的
      return -1;
    }
    if(nameiparent && *path == '\0'){
      vunlock(v);
      *out = v;
      return 0;
    }
    if(v->ops->lookup(v, name, &next) < 0){
      vunlock(v);
      vput(v);
      if(myproc()->pid == 1)
        printf("vfs_namex: lookup fail name=%s\n", name); //史方荣改的
      return -1;
    }
    vunlock(v);
    vput(v);
    v = next;
  }

  if(nameiparent){
    vput(v);
    if(myproc()->pid == 1)
      printf("vfs_namex: nameiparent fallthrough path=%s\n", path ? path : "(null)"); //史方荣改的
    return -1;
  }
  *out = v;
  return 0;
}
