#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "vfs.h" //史方荣改的：引入 VFS 接口

#define SCHED_MLFQ 0          //史方荣改的：多级反馈队列
#define SCHED_FAIR 1          //史方荣改的：简单公平调度
#define MLFQ_LEVELS 3         //史方荣改的：队列层数

static int sched_policy = SCHED_MLFQ; //史方荣改的：默认使用 MLFQ
static int mlfq_slices[MLFQ_LEVELS] = {1, 2, 4}; //史方荣改的：各级时间片（tick）
static int fair_slice = 4;    //史方荣改的：公平调度时间片

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// 史方荣改的：根据策略计算时间片
static inline int
sched_slice(struct proc *p)
{
  if(sched_policy == SCHED_MLFQ){
    int q = p->sched_queue;
    if(q < 0) q = 0;
    if(q >= MLFQ_LEVELS) q = MLFQ_LEVELS - 1;
    return mlfq_slices[q];
  }
  return fair_slice;
}

// 史方荣改的：初始化调度字段
static void
sched_init_proc(struct proc *p)
{
  p->sched_queue = 0;
  p->time_slice = sched_slice(p);
  p->vruntime = 0;
  p->runticks = 0;
}

// 史方荣改的：唤醒时重置优先级
void
sched_on_wakeup(struct proc *p)
{
  p->sched_queue = 0;
  p->time_slice = sched_slice(p);
}

// 史方荣改的：tick 驱动的抢占逻辑
void
sched_tick(void)
{
  struct proc *p = myproc();
  if(p == 0)
    return;
  p->runticks++;
  if(sched_policy == SCHED_FAIR){
    p->vruntime += 1;
    if(--p->time_slice <= 0){
      p->time_slice = fair_slice;
      yield();
    }
    return;
  }
  // MLFQ
  if(--p->time_slice <= 0){
    if(p->sched_queue < MLFQ_LEVELS - 1)
      p->sched_queue++;
    p->time_slice = sched_slice(p);
    yield();
  }
}

// 史方荣改的：调度器比较函数
static int
sched_better(struct proc *a, struct proc *b)
{
  if(b == 0)
    return 1;
  if(sched_policy == SCHED_MLFQ){
    if(a->sched_queue != b->sched_queue)
      return a->sched_queue < b->sched_queue;
    return a->runticks < b->runticks;
  }
  // 公平调度：选择 vruntime 最小者
  if(a->vruntime != b->vruntime)
    return a->vruntime < b->vruntime;
  return a->pid < b->pid;
}

int
sched_set_policy(int pol)
{
  if(pol != SCHED_MLFQ && pol != SCHED_FAIR)
    return -1;
  int old = sched_policy;
  sched_policy = pol;
  return old;
}

int
sched_get_policy(void)
{
  return sched_policy;
}

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  for(p = proc; p < &proc[NPROC]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;
  
  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;
  sched_init_proc(p); //史方荣改的：初始化调度字段

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;
  if(p->pagetable){
    if(p->tg && p->pagetable == p->tg->pagetable){
      acquire(&p->tg->lock);
      p->tg->refcnt--;
      int last = (p->tg->refcnt == 0);
      uint64 sz = p->tg->sz;
      pagetable_t pt = p->tg->pagetable;
      release(&p->tg->lock);
      if(last){
        proc_freepagetable(pt, sz);
        kfree(p->tg);
      }
    } else {
      proc_freepagetable(p->pagetable, p->sz);
      if(p->tg){
        acquire(&p->tg->lock);
        p->tg->refcnt--;
        int last = (p->tg->refcnt == 0);
        release(&p->tg->lock);
        if(last){
          kfree(p->tg);
        }
      }
    }
  }
  p->pagetable = 0;
  p->tg = 0;
  p->sz = 0;
  p->pid = 0;
  p->parent = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
  p->cwd = 0; //史方荣改的
  p->sched_queue = 0; //史方荣改的
  p->time_slice = 0;  //史方荣改的
  p->vruntime = 0;    //史方荣改的
  p->runticks = 0;    //史方荣改的
  p->futex_addr = 0;
  p->futex_next = 0;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = 0; // 将在首个 forkret 里指向 VFS 根 //史方荣改的
  p->tg = 0;

  p->state = RUNNABLE;

  release(&p->lock);
}

// 将 size 同步给线程组中所有线程
static void
tgroup_set_size(struct tgroup *tg, uint64 sz)
{
  acquire(&tg->lock);
  tg->sz = sz;
  release(&tg->lock);
  for(struct proc *m = proc; m < &proc[NPROC]; m++){
    if(m->tg == tg){
      m->sz = sz;
    }
  }
}

// 为线程组所有成员在 va 处建立同一物理页映射
static int
tgroup_map_page_others(struct tgroup *tg, struct proc *owner, uint64 va, uint64 pa, int perm)
{
  for(struct proc *m = proc; m < &proc[NPROC]; m++){
    if(m == owner || m->tg != tg)
      continue;
    acquire(&m->lock);
    if(mappages(m->pagetable, va, PGSIZE, pa, perm) != 0){
      release(&m->lock);
      return -1;
    }
    release(&m->lock);
  }
  return 0;
}

// 在所有线程上卸载一段映射（可用于 shrink 或失败回滚）
static void
tgroup_unmap(struct tgroup *tg, uint64 va, int npages)
{
  for(struct proc *m = proc; m < &proc[NPROC]; m++){
    if(m->tg != tg)
      continue;
    acquire(&m->lock);
    uvmunmap(m->pagetable, va, npages, 1);
    release(&m->lock);
  }
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  if(p->tg == 0){
    sz = getprocsz(p);
    if(n > 0){
      if(sz + n > TRAPFRAME) {
        return -2; // 溢出
      }
      if((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
        return -3; // 内存不足
      }
    } else if(n < 0){
      sz = uvmdealloc(p->pagetable, sz, sz + n);
    }
    setprocsz(p, sz);
    return 0;
  }

  // 线程组共享：把新增/删除的页同步映射给所有线程
  uint64 oldsz = getprocsz(p);
  long long newsize_signed = (long long)oldsz + n;
  if(newsize_signed < 0)
    return -1;
  uint64 newsz = (uint64)newsize_signed;
  if(newsz > TRAPFRAME)
    return -2;
  if(n > 0){
    uint64 a;
    uint64 start = PGROUNDUP(oldsz);
    for(a = start; a < newsz; a += PGSIZE){
      char *mem = kalloc();
      if(mem == 0){
        tgroup_unmap(p->tg, start, (a - start)/PGSIZE);
        return -3;
      }
      memset(mem, 0, PGSIZE);
      // 先给当前线程建立映射，再同步到其它线程
      if(mappages(p->pagetable, a, PGSIZE, (uint64)mem, PTE_R|PTE_W|PTE_U) != 0){
        kfree(mem);
        tgroup_unmap(p->tg, start, (a - start)/PGSIZE);
        return -3;
      }
      if(tgroup_map_page_others(p->tg, p, a, (uint64)mem, PTE_R|PTE_W|PTE_U) < 0){
        tgroup_unmap(p->tg, start, (a - start)/PGSIZE + 1);
        return -3;
      }
    }
  } else if(n < 0){
    uint64 start = PGROUNDUP(newsz);
    uint64 end = PGROUNDUP(oldsz);
    if(end > start){
      int npages = (end - start) / PGSIZE;
      tgroup_unmap(p->tg, start, npages);
    }
  }
  tgroup_set_size(p->tg, newsz);
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy user memory from parent to child.
  if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;
  np->tg = 0;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for(i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = p->cwd; //史方荣改的：继承 vnode cwd
  if(np->cwd)
    vref(np->cwd); //史方荣改的

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC]; pp++){
    if(pp->parent == p){
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if(p == initproc)
    panic("init exiting");

  // Close all open files.
  for(int fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd]){
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  if(p->cwd)
    vput(p->cwd); //史方荣改的
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);
  
  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++){
      if(pp->parent == p){
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if(pp->state == ZOMBIE){
          // Found one.
          pid = pp->pid;
          if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                  sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    // Wait for a child to exit.
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for(;;){
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    struct proc *best = 0;
    // 先扫描选出最优 RUNNABLE 进程 //史方荣改的
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == RUNNABLE && sched_better(p, best)){
        best = p;
      }
      release(&p->lock);
    }

    if(best){
      acquire(&best->lock);
      if(best->state == RUNNABLE){
        best->state = RUNNING;
        best->time_slice = sched_slice(best); //史方荣改的：刷新时间片
        c->proc = best;
        swtch(&c->context, &best->context);
        c->proc = 0;
      }
      release(&best->lock);
    } else {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
    }
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock))
    panic("sched p->lock");
  if(mycpu()->noff != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched RUNNING");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
   p->time_slice = sched_slice(p); //史方荣改的：重新设置时间片
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);
    // 确保 initproc 拥有有效的 cwd
    if(p->cwd == 0 && vfs_root){ //史方荣改的：初始化 cwd 指向 VFS 根
      vref(vfs_root); //史方荣改的
      p->cwd = vfs_root; //史方荣改的
    }

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Sleep on channel chan, releasing condition lock lk.
// Re-acquires lk when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  // Must acquire p->lock in order to
  // change p->state and then call sched.
  // Once we hold p->lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup locks p->lock),
  // so it's okay to release lk.

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on channel chan.
// Caller should hold the condition lock.
void
wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
        sched_on_wakeup(p); //史方荣改的：唤醒后提升优先级
      }
      release(&p->lock);
    }
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
      p->killed = 1;
      if(p->state == SLEEPING){
        // Wake process from sleep().
        p->state = RUNNABLE;
        sched_on_wakeup(p); //史方荣改的
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->pid, state, p->name);
    if(p->isthread)
      printf(" [thr tg=%p]", p->tg);
    printf("\n");
  }
}
// helpers to get/set p->sz via functions for possible shared case
uint64 getprocsz(struct proc *p){
  if(p->tg){
    acquire(&p->tg->lock);
    uint64 s = p->tg->sz;
    release(&p->tg->lock);
    return s;
  }
  return p->sz;
}
void setprocsz(struct proc *p, uint64 sz){
  if(p->tg){
    tgroup_set_size(p->tg, sz);
    return;
  }
  p->sz = sz;
}
