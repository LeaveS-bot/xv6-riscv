// futex 等待/唤醒，使用哈希桶链表，支持超时（timespec 相对时间）
#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "memlayout.h"
#include "riscv.h"
#include "proc.h"
#include "defs.h"

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_PRIVATE_FLAG 128

#define NFUTBUCKET 64
// 粗略估算 1 tick ~0.1s；将 1e9ns 换算为 tick
#define TICK_NSEC 100000000

struct fut_bucket {
  struct spinlock lock;
  struct proc *head;
};

static struct fut_bucket fbuckets[NFUTBUCKET];
extern struct proc proc[NPROC];
extern uint ticks;
extern struct spinlock tickslock;

static inline struct fut_bucket*
futex_bucket(uint64 uaddr)
{
  return &fbuckets[(uaddr >> 3) % NFUTBUCKET];
}

static inline uint
read_ticks(void)
{
  acquire(&tickslock);
  uint t = ticks;
  release(&tickslock);
  return t;
}

static void
remove_from_bucket(struct fut_bucket *b, struct proc *p)
{
  struct proc **cur = &b->head;
  while(*cur){
    if(*cur == p){
      *cur = p->futex_next;
      p->futex_next = 0;
      p->futex_addr = 0;
      return;
    }
    cur = &((*cur)->futex_next);
  }
}

void
futexinit(void)
{
  for(int i = 0; i < NFUTBUCKET; i++){
    initlock(&fbuckets[i].lock, "futexb");
    fbuckets[i].head = 0;
  }
}

// 将用户 timespec 转为 tick 超时；无超时返回 0。
static int
parse_timeout(uint64 uts, uint *deadline_out, uint start)
{
  if(uts == 0){
    *deadline_out = 0;
    return 0;
  }
  struct {
    long tv_sec;
    long tv_nsec;
  } ts;
  if(copyin(myproc()->pagetable, (char *)&ts, uts, sizeof(ts)) < 0)
    return -1;
  if(ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000)
    return -1;
  uint64 ticks_add = (uint64)ts.tv_sec * (1000000000 / TICK_NSEC);
  if(ts.tv_nsec > 0)
    ticks_add += (ts.tv_nsec + TICK_NSEC - 1) / TICK_NSEC;
  if(ticks_add == 0 && (ts.tv_sec > 0 || ts.tv_nsec > 0))
    ticks_add = 1;
  *deadline_out = start + (uint)ticks_add;
  return 0;
}

// 睡眠等待：只有当用户地址中的值仍等于 expected 才入睡，可选超时。
int
futex_wait(uint64 uaddr, uint expected, uint64 uts)
{
  struct proc *p = myproc();
  uint start = read_ticks();
  uint deadline = 0;
  if(uts && parse_timeout(uts, &deadline, start) != 0){
    // 非法 timespec
    return -1;
  }
  int use_timeout = (uts != 0);
  uint cur;
  if(copyin(p->pagetable, (char *)&cur, uaddr, sizeof(cur)) < 0)
    return -1;
  if(cur != expected)
    return -1;

  // 超时等待：简单轮询，避免一直阻塞无唤醒源
  if(use_timeout){
    while(cur == expected){
      uint now = read_ticks();
      if(now >= deadline)
        return -1;
      // 轻量让出 CPU，避免忙等
      __asm volatile("wfi");
      if(copyin(p->pagetable, (char *)&cur, uaddr, sizeof(cur)) < 0)
        return -1;
    }
    return 0;
  }
  struct fut_bucket *b = futex_bucket(uaddr);

  acquire(&b->lock);
  // 插入哈希桶
  p->futex_addr = (void*)uaddr;
  p->futex_next = b->head;
  b->head = p;

  int ret = 0;
  for(;;){
    if(use_timeout){
      uint now = read_ticks();
      if(now >= deadline){
        // 超时，移除并返回 -1
        remove_from_bucket(b, p);
        ret = -1;
        break;
      }
    }
    sleep(p, &b->lock); // 睡眠，等待 futex_wake 或超时后循环检查
    // 返回时 bucket 锁已再次持有
    if(p->futex_addr == 0){
      ret = 0; // 被唤醒
      break;
    }
  }
  // 收尾清理
  if(p->futex_addr)
    remove_from_bucket(b, p);
  release(&b->lock);
  return ret;
}

// 唤醒最多 nwake 个在 uaddr 上等待的线程，返回实际唤醒数量
int
futex_wake(uint64 uaddr, int nwake)
{
  if(nwake <= 0)
    return 0;
  int woken = 0;
  struct fut_bucket *b = futex_bucket(uaddr);
  acquire(&b->lock);
  struct proc *p = b->head;
  while(p && woken < nwake){
    if(p->futex_addr == (void*)uaddr){
      struct proc *next = p->futex_next;
      remove_from_bucket(b, p);
      wakeup(p);
      woken++;
      p = next;
      continue;
    }
    p = p->futex_next;
  }
  release(&b->lock);
  return woken;
}

uint64
sys_futex(void)
{
  uint64 uaddr, timeout, uaddr2;
  int op, val, val3;

  argaddr(0, &uaddr);
  argint(1, &op);
  argint(2, &val);
  argaddr(3, &timeout);
  argaddr(4, &uaddr2);
  argint(5, &val3);
  (void)uaddr2;
  (void)val3;

  int flags = op & FUTEX_PRIVATE_FLAG;
  op &= ~FUTEX_PRIVATE_FLAG;
  (void)flags; // 当前忽略私有标志

  switch(op){
  case FUTEX_WAIT:
    return futex_wait(uaddr, (uint)val, timeout);
  case FUTEX_WAKE:
    return futex_wake(uaddr, val);
  default:
    return -1;
  }
}
