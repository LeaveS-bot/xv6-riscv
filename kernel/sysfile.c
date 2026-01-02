//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
#include "vfs.h" //史方荣改的：使用 VFS 接口

// Fetch the nth word-sized system call argument as a file descriptor
// and return both the descriptor and the corresponding struct file.
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd;
  struct file *f;

  argint(n, &fd);
  if(fd < 0 || fd >= NOFILE || (f=myproc()->ofile[fd]) == 0)
    return -1;
  if(pfd)
    *pfd = fd;
  if(pf)
    *pf = f;
  return 0;
}

// Allocate a file descriptor for the given file.
// Takes over file reference from caller on success.
static int
fdalloc(struct file *f)
{
  int fd;
  struct proc *p = myproc();

  for(fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd] == 0){
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if(argfd(0, 0, &f) < 0)
    return -1;
  if((fd=fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;
  return fileread(f, p, n);
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;
  
  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;

  return filewrite(f, p, n);
}

uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if(argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  if(argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

// Create the path new as a link to the same inode as old.
uint64
sys_link(void)
{
  // 暂不支持跨 VFS 的硬链接；若需要可在 vops 增加 link 方法。
  return -1;
}

uint64
sys_unlink(void)
{
  char name[DIRSIZ], path[MAXPATH];
  struct vnode *dp; //史方荣改的：目录 vnode

  if(argstr(0, path, MAXPATH) < 0)
    return -1;

  begin_op();
  if(vfs_namex(path, 1, name, &dp) < 0){
    end_op();
    return -1;
  }

  if(namecmp(name, ".") == 0 || namecmp(name, "..") == 0) //史方荣改的：保护目录
    goto bad;

  if(dp->ops->unlink == 0)
    goto bad;
  if(dp->ops->unlink(dp, name) < 0)
    goto bad;

  vput(dp);
  end_op();
  return 0;

bad:
  vput(dp);
  end_op();
  return -1;
}

static struct vnode*
create(char *path, short type, short major, short minor)
{
  char name[DIRSIZ];
  struct vnode *dp, *vn; //史方荣改的：vnode 版本 create

  if(vfs_namex(path, 1, name, &dp) < 0){
    if(myproc()->pid == 1)
      printf("create: vfs_namex failed path=%s\n", path); //史方荣改的
    return 0;
  }

  if(dp->ops->create == 0){
    vput(dp);
    if(myproc()->pid == 1)
      printf("create: no create op path=%s\n", path); //史方荣改的
    return 0;
  }

  if(dp->ops->create(dp, name, type, major, minor, &vn) < 0){
    vput(dp);
    if(myproc()->pid == 1)
      printf("create: create op failed path=%s name=%s\n", path, name); //史方荣改的
    return 0;
  }

  vput(dp);
  return vn;
}

uint64
sys_open(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  int n;
  struct vnode *vn = 0, *dp = 0;
  char name[DIRSIZ];
  struct stat st;

  argint(1, &omode);
  if((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

  begin_op();
  if(myproc()->pid == 1) //史方荣改的：调试 init 阶段打开
    printf("sys_open pid1 path=%s omode=%d\n", path, omode);

  if(omode & O_CREATE){ //史方荣改的：通过 VFS create
    if(vfs_namex(path, 1, name, &dp) < 0){
      end_op();
      if(myproc()->pid == 1)
        printf("sys_open pid1 create vfs_namex fail\n"); //史方荣改的
      return -1;
    }
    if(dp->ops->create == 0 || dp->ops->create(dp, name, T_FILE, 0, 0, &vn) < 0){
      vput(dp);
      end_op();
      if(myproc()->pid == 1)
        printf("sys_open pid1 create dp->create fail\n"); //史方荣改的
      return -1;
    }
    vput(dp);
  } else { //史方荣改的：普通打开走 vfs_namex
    if(vfs_namex(path, 0, name, &vn) < 0){
      // 特判 pid1 打开 console 时，虚拟创建设备文件，避免只读 FAT32 根缺少节点 //史方荣改的
      if(myproc()->pid == 1 &&
         path[0]=='c' && path[1]=='o' && path[2]=='n' && path[3]=='s' && path[4]=='o' && path[5]=='l' && path[6]=='e' && path[7]==0){
        if((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0){
          if(f) fileclose(f);
          end_op();
          return -1;
        }
        f->type = FD_DEVICE;
        f->major = CONSOLE;
        f->readable = 1;
        f->writable = 1;
        f->vn = 0;
        end_op();
        printf("sys_open pid1 virtual console fd=%d\n", fd); //史方荣改的
        return fd;
      }
      end_op();
      if(myproc()->pid == 1)
        printf("sys_open pid1 lookup fail\n"); //史方荣改的
      return -1;
    }
    if(vn->type == T_DIR && omode != O_RDONLY){
      vput(vn);
      end_op();
      return -1;
    }
  }

  vn->ops->getattr(vn, &st); //史方荣改的：获取 stat
  if(st.type == T_DEVICE && (st.major < 0 || st.major >= NDEV)){
    vput(vn);
    end_op();
    return -1;
  }

  if((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0){
    if(f)
      fileclose(f);
    vput(vn);
    end_op();
    return -1;
  }

  if(st.type == T_DEVICE){
    f->type = FD_DEVICE;
    f->major = st.major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  f->vn = vn; //史方荣改的：文件持有 vnode
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

  if((omode & O_TRUNC) && st.type == T_FILE && vn->ops->truncate)
    vn->ops->truncate(vn, 0); //史方荣改的：调用 vnode 截断

  end_op();

  if(myproc()->pid == 1 && path[0]=='c' && path[1]=='o' && path[2]=='n') //史方荣改的：调试 console 打开结果
    printf("sys_open pid1 console ret fd=%d\n", fd);

  return fd;
}

uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct vnode *vn;

  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || (vn = create(path, T_DIR, 0, 0)) == 0){ //史方荣改的
    end_op();
    return -1;
  }
  vput(vn);
  end_op();
  return 0;
}

uint64
sys_mknod(void)
{
  struct vnode *vn;
  char path[MAXPATH];
  int major, minor;

  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if((argstr(0, path, MAXPATH)) < 0){
    end_op();
    return -1;
  }
  if(myproc()->pid == 1) //史方荣改的：调试 init 阶段创建节点
    printf("sys_mknod pid1 path=%s major=%d minor=%d\n", path, major, minor);
  if((vn = create(path, T_DEVICE, major, minor)) == 0){ //史方荣改的
    if(myproc()->pid == 1)
      printf("sys_mknod pid1 create failed\n");
    end_op();
    return -1;
  }
  vput(vn);
  end_op();
  return 0;
}

uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct proc *p = myproc();
  struct vnode *vn; //史方荣改的：目录 vnode
  char name[DIRSIZ];
  
  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || vfs_namex(path, 0, name, &vn) < 0){
    end_op();
    return -1;
  }
  if(vn->type != T_DIR){
    vput(vn);
    end_op();
    return -1;
  }
  if(p->cwd)
    vput(p->cwd);
  end_op();
  p->cwd = vn;
  return 0;
}

uint64
sys_exec(void)
{
  char path[MAXPATH], *argv[MAXARG];
  int i;
  uint64 uargv, uarg;

  argaddr(1, &uargv);
  if(argstr(0, path, MAXPATH) < 0) {
    return -1;
  }
  memset(argv, 0, sizeof(argv));
  for(i=0;; i++){
    if(i >= NELEM(argv)){
      goto bad;
    }
    if(fetchaddr(uargv+sizeof(uint64)*i, (uint64*)&uarg) < 0){
      goto bad;
    }
    if(uarg == 0){
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if(argv[i] == 0)
      goto bad;
    if(fetchstr(uarg, argv[i], PGSIZE) < 0)
      goto bad;
  }

  int ret = kexec(path, argv);

  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);

  return ret;

 bad:
  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);
  return -1;
}

uint64
sys_pipe(void)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd0, fd1;
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  if(pipealloc(&rf, &wf) < 0)
    return -1;
  fd0 = -1;
  if((fd0 = fdalloc(rf)) < 0 || (fd1 = fdalloc(wf)) < 0){
    if(fd0 >= 0)
      p->ofile[fd0] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  if(copyout(p->pagetable, fdarray, (char*)&fd0, sizeof(fd0)) < 0 ||
     copyout(p->pagetable, fdarray+sizeof(fd0), (char *)&fd1, sizeof(fd1)) < 0){
    p->ofile[fd0] = 0;
    p->ofile[fd1] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  return 0;
}
