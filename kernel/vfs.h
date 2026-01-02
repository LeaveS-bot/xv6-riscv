// 简易 VFS 抽象 //史方荣改的
#pragma once
#include "types.h"
#include "stat.h"
#include "sleeplock.h"

struct vnode;

struct vops {
  int  (*lookup)(struct vnode *d, const char *name, struct vnode **out);
  int  (*create)(struct vnode *d, const char *name, short type, short major, short minor, struct vnode **out);
  int  (*readat)(struct vnode *v, int user, uint64 dst, uint off, uint n);
  int  (*writeat)(struct vnode *v, int user, uint64 src, uint off, uint n);
  int  (*readdir)(struct vnode *d, int user, uint64 dst, uint off, uint n);
  int  (*truncate)(struct vnode *v, uint newsize);
  int  (*unlink)(struct vnode *d, const char *name);
  void (*getattr)(struct vnode *v, struct stat *st);
  void (*put)(struct vnode *v);
};

struct vnode {
  struct vops *ops;
  void *priv;     // 驱动私有数据（inode* 或 FAT node）
  int type;       // T_FILE/T_DIR/...
  int dev;
  int ref;
  struct sleeplock lock;
};

void vfs_init(void);
struct vnode *vget(struct vops *ops, void *priv, int type, int dev);
void vref(struct vnode *v);
void vput(struct vnode *v);
void vlock(struct vnode *v);
void vunlock(struct vnode *v);
void vfs_set_root(struct vnode *v);
extern struct vnode *vfs_root;
int vfs_namex(char *path, int nameiparent, char *name, struct vnode **out);
