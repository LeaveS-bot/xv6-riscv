#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"

// Fetch the uint64 at addr from the current process.
int
fetchaddr(uint64 addr, uint64 *ip)
{
  struct proc *p = myproc();
  if(addr >= p->sz || addr+sizeof(uint64) > p->sz) // both tests needed, in case of overflow
    return -1;
  if(copyin(p->pagetable, (char *)ip, addr, sizeof(*ip)) != 0)
    return -1;
  return 0;
}

// Fetch the nul-terminated string at addr from the current process.
// Returns length of string, not including nul, or -1 for error.
int
fetchstr(uint64 addr, char *buf, int max)
{
  struct proc *p = myproc();
  if(copyinstr(p->pagetable, buf, addr, max) < 0)
    return -1;
  return strlen(buf);
}

static uint64
argraw(int n)
{
  struct proc *p = myproc();
  switch (n) {
  case 0:
    return p->trapframe->a0;
  case 1:
    return p->trapframe->a1;
  case 2:
    return p->trapframe->a2;
  case 3:
    return p->trapframe->a3;
  case 4:
    return p->trapframe->a4;
  case 5:
    return p->trapframe->a5;
  }
  panic("argraw");
  return -1;
}

// Fetch the nth 32-bit system call argument.
void
argint(int n, int *ip)
{
  *ip = argraw(n);
}

// Retrieve an argument as a pointer.
// Doesn't check for legality, since
// copyin/copyout will do that.
void
argaddr(int n, uint64 *ip)
{
  *ip = argraw(n);
}

// Fetch the nth word-sized system call argument as a null-terminated string.
// Copies into buf, at most max.
// Returns string length if OK (including nul), -1 if error.
int
argstr(int n, char *buf, int max)
{
  uint64 addr;
  argaddr(n, &addr);
  return fetchstr(addr, buf, max);
}

// Prototypes for the functions that handle system calls.
extern uint64 sys_fork(void);
extern uint64 sys_exit(void);
extern uint64 sys_wait(void);
extern uint64 sys_pipe(void);
extern uint64 sys_read(void);
extern uint64 sys_kill(void);
extern uint64 sys_exec(void);
extern uint64 sys_fstat(void);
extern uint64 sys_chdir(void);
extern uint64 sys_dup(void);
extern uint64 sys_getpid(void);
extern uint64 sys_sbrk(void);
extern uint64 sys_pause(void);
extern uint64 sys_uptime(void);
extern uint64 sys_open(void);
extern uint64 sys_write(void);
extern uint64 sys_mknod(void);
extern uint64 sys_unlink(void);
extern uint64 sys_link(void);
extern uint64 sys_mkdir(void);
extern uint64 sys_close(void);
extern uint64 sys_lseek(void);     //史方荣改的
extern uint64 sys_ftruncate(void); //史方荣改的
extern uint64 sys_pread(void);     //史方荣改的
extern uint64 sys_pwrite(void);    //史方荣改的
extern uint64 sys_fsync(void);     //史方荣改的
extern uint64 sys_statfs(void);    //史方荣改的
extern uint64 sys_meminfo(void);
extern uint64 sys_maphuge(void);
extern uint64 sys_pcstat(void);
extern uint64 sys_pcreclaim(void);
extern uint64 sys_futex(void);
extern uint64 sys_schedctl(void);
extern uint64 sys_vmmapinfo(void);
extern uint64 sys_netping(void);
extern uint64 sys_udpsend(void);
extern uint64 sys_udprecv(void);
extern uint64 sys_tcpconnect(void);
extern uint64 sys_tcpsend(void);
extern uint64 sys_tcprecv(void);
extern uint64 sys_tcpclose(void);
// new thread syscalls
extern uint64 sys_clone(void);
extern uint64 sys_join(void);
extern uint64 sys_thread_exit(void);

// An array mapping syscall numbers from syscall.h
// to the function that handles the system call.
static uint64 (*syscalls[])(void) = {
[SYS_fork]    sys_fork,
[SYS_exit]    sys_exit,
[SYS_wait]    sys_wait,
[SYS_pipe]    sys_pipe,
[SYS_read]    sys_read,
[SYS_kill]    sys_kill,
[SYS_exec]    sys_exec,
[SYS_fstat]   sys_fstat,
[SYS_chdir]   sys_chdir,
[SYS_dup]     sys_dup,
[SYS_getpid]  sys_getpid,
[SYS_sbrk]    sys_sbrk,
[SYS_pause]   sys_pause,
[SYS_uptime]  sys_uptime,
[SYS_open]    sys_open,
[SYS_write]   sys_write,
[SYS_mknod]   sys_mknod,
[SYS_unlink]  sys_unlink,
[SYS_link]    sys_link,
[SYS_mkdir]   sys_mkdir,
[SYS_close]       sys_close,
[SYS_futex]       sys_futex,
[SYS_clone]       sys_clone,
[SYS_join]        sys_join,
[SYS_thread_exit] sys_thread_exit,
[SYS_lseek]       sys_lseek,     //史方荣改的
[SYS_ftruncate]   sys_ftruncate, //史方荣改的
[SYS_pread]       sys_pread,     //史方荣改的
[SYS_pwrite]      sys_pwrite,    //史方荣改的
[SYS_fsync]       sys_fsync,     //史方荣改的
[SYS_statfs]      sys_statfs,    //史方荣改的
[SYS_meminfo]     sys_meminfo,
[SYS_maphuge]     sys_maphuge,
[SYS_pcstat]      sys_pcstat,
[SYS_pcreclaim]   sys_pcreclaim,
[SYS_schedctl]    sys_schedctl,
[SYS_vmmapinfo]   sys_vmmapinfo,
[SYS_netping]     sys_netping,
[SYS_udpsend]     sys_udpsend,
[SYS_udprecv]     sys_udprecv,
[SYS_tcpconnect]  sys_tcpconnect,
[SYS_tcpsend]     sys_tcpsend,
[SYS_tcprecv]     sys_tcprecv,
[SYS_tcpclose]    sys_tcpclose,
};

void
syscall(void)
{
  int num;
  struct proc *p = myproc();

  num = p->trapframe->a7;
  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    // Use num to lookup the system call function for num, call it,
    // and store its return value in p->trapframe->a0
    p->trapframe->a0 = syscalls[num]();
  } else {
    printf("%d %s: unknown sys call %d\n",
            p->pid, p->name, num);
    p->trapframe->a0 = -1;
  }
}
