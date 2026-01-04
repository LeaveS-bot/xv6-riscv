/* Copy-on-Write support imported from riscv-riscv variant (adapted) */
#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "memlayout.h"
#include "riscv.h"
#include "proc.h"
#include "defs.h"

extern struct proc proc[NPROC];

static void
kill_tgroup(struct tgroup *tg)
{
  if(tg == 0)
    return;
  for(struct proc *p = proc; p < &proc[NPROC]; p++){
    if(p->tg == tg){
      setkilled(p);
    }
  }
}
static struct {
  struct spinlock lock;
  int refs[(PHYSTOP - KERNBASE) / PGSIZE];
} cow;

static inline int pa2pn(uint64 pa) { return (pa - KERNBASE) / PGSIZE; }

void cowinit(void) { initlock(&cow.lock, "cow"); }

void cow_incref(uint64 pa) {
  if(pa < KERNBASE || pa >= PHYSTOP) return;
  acquire(&cow.lock);
  cow.refs[pa2pn(pa)]++;
  release(&cow.lock);
}

int cow_decref(uint64 pa) {
  if(pa < KERNBASE || pa >= PHYSTOP) return 0;
  acquire(&cow.lock);
  int *p = &cow.refs[pa2pn(pa)];
  int r = --(*p);
  release(&cow.lock);
  return r;
}

int cow_getref(uint64 pa) {
  if(pa < KERNBASE || pa >= PHYSTOP) return 0;
  acquire(&cow.lock);
  int r = cow.refs[pa2pn(pa)];
  release(&cow.lock);
  return r;
}

int cow_uvmcopy(pagetable_t old, pagetable_t new, uint64 sz) {
  pte_t *pte;
  uint64 pa, i;
  uint flags;
  for(i = 0; i < sz; i += PGSIZE){
    if((pte = walk(old, i, 0)) == 0)
      continue;
    if((*pte & PTE_V) == 0)
      continue;
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if(flags & PTE_W){
      flags = (flags & ~PTE_W) | PTE_COW;
      // parent also becomes read-only + COW
      *pte = PA2PTE(pa) | flags;
    }
    if(mappages(new, i, PGSIZE, pa, flags) != 0){
      goto err;
    }
    cow_incref(pa);
  }
  return 0;
 err:
  uvmunmap(new, 0, i/PGSIZE, 0);
  return -1;
}

int cow_handle_fault(pagetable_t pagetable, uint64 va) {
  pte_t *pte = walk(pagetable, va, 0);
  if(pte == 0) return 0;
  if(!(*pte & PTE_V)) return 0;
  if(!(*pte & PTE_U)) return 0;
  if(!(*pte & PTE_COW)) return 0; // not a COW mapping
  uint64 pa = PTE2PA(*pte);
  char *mem = kalloc();
  if(mem == 0) return 0;
  memmove(mem, (char*)pa, PGSIZE);
  uint flags = (PTE_FLAGS(*pte) | PTE_W) & ~PTE_COW;
  uvmunmap(pagetable, PGROUNDDOWN(va), 1, 0);
  if(mappages(pagetable, PGROUNDDOWN(va), PGSIZE, (uint64)mem, flags) != 0){
    kfree(mem);
    return 0;
  }
  // 如果当前进程属于线程组，把新页同步到其它线程页表，确保写时复制后线程仍共享
  struct proc *p = myproc();
  if(p && p->tg){
    for(struct proc *m = proc; m < &proc[NPROC]; m++){
      if(m == p || m->tg != p->tg)
        continue;
      acquire(&m->lock);
      uvmunmap(m->pagetable, PGROUNDDOWN(va), 1, 1);
      if(mappages(m->pagetable, PGROUNDDOWN(va), PGSIZE, (uint64)mem, flags) != 0){
        release(&m->lock);
        kill_tgroup(p->tg);
        return (uint64)mem;
      }
      release(&m->lock);
    }
  }
  if(pa != (uint64)zero_page && cow_decref(pa) == 0){
    kfree((void*)pa);
  }
  return (uint64)mem;
}
