// Minimal clone/join/thread_exit syscalls (sharing address space)
#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "memlayout.h"
#include "riscv.h"
#include "proc.h"
#include "defs.h"

extern struct proc proc[NPROC];

static int
share_uvm(pagetable_t from, pagetable_t to, uint64 sz)
{
  for(uint64 a = 0; a < sz; a += PGSIZE){
    pte_t *pte = walk(from, a, 0);
    if(pte == 0) continue;
    if((*pte & PTE_V) == 0) continue;
    if((*pte & PTE_U) == 0) continue;
    uint64 pa = PTE2PA(*pte);
    uint flags = PTE_FLAGS(*pte);
    // Drop COW on shared pages for threads; make writable if it was COW
    if(flags & PTE_COW){
      flags = (flags & ~PTE_COW) | PTE_W;
    }
    if(mappages(to, a, PGSIZE, pa, flags) != 0)
      return -1;
  }
  return 0;
}

uint64 sys_clone(void)
{
  uint64 fn, arg, stack;
  argaddr(0, &fn);
  argaddr(1, &arg);
  argaddr(2, &stack);

  struct proc *p = myproc();
  int pid = kfork();
  if(pid < 0)
    return -1;

  // Find the new child by pid and rewire its pagetable to share pages
  for(struct proc *np = proc; np < &proc[NPROC]; np++){
    acquire(&np->lock);
    if(np->pid == pid){
      uint64 psz = getprocsz(p);
      // Build a fresh pagetable (with trampoline+trapframe) and map shared pages
      pagetable_t newpt = proc_pagetable(np);
      if(newpt == 0){ release(&np->lock); return -1; }
      if(share_uvm(p->pagetable, newpt, psz) < 0){
        // Best effort cleanup
        uvmunmap(newpt, 0, PGROUNDUP(psz)/PGSIZE, 0);
        release(&np->lock);
        return -1;
      }
      // swap in new pagetable, free the copied one from kfork
      pagetable_t oldpt = np->pagetable;
      uint64 oldsz = np->sz;
      np->pagetable = newpt;
      np->sz = psz;
      proc_freepagetable(oldpt, oldsz);

      // Override entry point/args/stack for thread start
      *(np->trapframe) = *(p->trapframe);
      np->trapframe->epc = fn;
      np->trapframe->a0  = arg;
      if(stack) np->trapframe->sp = stack;
      np->isthread = 1;
      release(&np->lock);
      break;
    }
    release(&np->lock);
  }
  return pid;
}

uint64 sys_join(void)
{
  int tid; uint64 uret;
  argint(0, &tid);
  argaddr(1, &uret);
  for(;;){
    int pid = kwait(uret);
    if(pid < 0) return -1;
    if(pid == tid) return pid;
  }
}

uint64 sys_thread_exit(void)
{
  uint64 retval;
  argaddr(0, &retval);
  kexit((int)retval);
  return 0;
}
