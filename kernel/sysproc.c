#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "meminfo.h"
#include "vmmapinfo.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = getprocsz(myproc());

  if(t == SBRK_EAGER || n < 0) {
    if(growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if(addr + n < addr)
      return -1;
    if(addr + n > TRAPFRAME)
      return -1;
    setprocsz(myproc(), addr + n);
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

// Return basic memory statistics.
uint64
sys_meminfo(void)
{
  uint64 uptr;
  argaddr(0, &uptr);
  struct meminfo mi;
  kmem_stats(&mi);
  if(copyout(myproc()->pagetable, uptr, (char*)&mi, sizeof(mi)) < 0)
    return -1;
  return 0;
}

// Query mapping info for a user virtual address (debugging/experiments).
uint64
sys_vmmapinfo(void)
{
  uint64 uva, uptr;
  argaddr(0, &uva);
  argaddr(1, &uptr);

  struct proc *p = myproc();
  struct vmmapinfo mi;
  memset(&mi, 0, sizeof(mi));

  uint64 va = PGROUNDDOWN(uva);
  mi.va = va;

  pte_t *pte = walk(p->pagetable, va, 0);
  if(pte == 0 || (*pte & PTE_V) == 0){
    mi.present = 0;
  } else {
    mi.present = 1;
    mi.flags = PTE_FLAGS(*pte);
    mi.pa = PTE2PA(*pte);
    mi.is_zero = (mi.pa == (uint64)zero_page);
    mi.cow_ref = cow_getref(mi.pa);
  }

  if(copyout(p->pagetable, uptr, (char*)&mi, sizeof(mi)) < 0)
    return -1;
  return 0;
}

// Map n huge pages (2MB each) at the end of process memory; returns start va.
uint64
sys_maphuge(void)
{
  int n;
  argint(0, &n);
  if(n <= 0 || n > 16) // simple guard
    return -1;
  struct proc *p = myproc();
  uint64 sz = getprocsz(p);
  uint64 start = HUGEPGROUNDUP(sz);
  uint64 end = start + (uint64)n * HUGEPGSIZE;
  if(end > TRAPFRAME)
    return -1;
  for(int i = 0; i < n; i++){
    void *pa = alloc_pages(9); // 2MB
    if(pa == 0)
      return -1;
    if(mappages_huge(p->pagetable, start + (uint64)i * HUGEPGSIZE, HUGEPGSIZE, (uint64)pa, PTE_R|PTE_W|PTE_U) < 0)
      return -1;
  }
  setprocsz(p, end);
  return start;
}

// Page cache stats: fill meminfo-like struct with only cache counters.
uint64
sys_pcstat(void)
{
  uint64 uptr;
  argaddr(0, &uptr);
  struct meminfo mi;
  // reuse kmem_stats but only interested in pc_* fields
  kmem_stats(&mi);
  // clear unrelated fields for clarity
  mi.total_pages = mi.free_pages = mi.slab_pages = mi.slab_objects = 0;
  if(copyout(myproc()->pagetable, uptr, (char*)&mi, sizeof(mi)) < 0)
    return -1;
  return 0;
}

// Manual page cache reclaim; returns reclaimed count.
uint64
sys_pcreclaim(void)
{
  int n;
  argint(0, &n);
  if(n <= 0)
    return 0;
  return pagecache_reclaim(n);
}

// 运行时切换调度策略，返回旧策略
uint64
sys_schedctl(void)
{
  int pol;
  argint(0, &pol);
  return sched_set_policy(pol);
}
