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
#include "net.h"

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

// Send an ICMP echo request to the specified IPv4 (u32 big-endian).
uint64
sys_netping(void)
{
  int iparg;
  argint(0, &iparg);
  uint32 ip = (uint32)iparg;
  uint8 dst[4];
  dst[0] = (ip >> 24) & 0xff;
  dst[1] = (ip >> 16) & 0xff;
  dst[2] = (ip >> 8) & 0xff;
  dst[3] = ip & 0xff;
  if(net_send_ping(dst) < 0)
    return -1;
  return 0;
}

// Send one UDP datagram to dst_ip:dst_port with optional source port.
uint64
sys_udpsend(void)
{
  int iparg, dport, sport, len;
  uint64 uaddr;
  argint(0, &iparg);
  argint(1, &dport);
  argint(2, &sport);
  argaddr(3, &uaddr);
  argint(4, &len);

  if(len < 0 || len > UDP_MAX_PAYLOAD)
    return -1;

  char *kbuf = 0;
  if(len > 0){
    kbuf = (char *)kmalloc(len);
    if(!kbuf)
      return -1;
    if(copyin(myproc()->pagetable, kbuf, uaddr, len) < 0){
      kmfree(kbuf);
      return -1;
    }
  }

  uint8 dst[4];
  dst[0] = (iparg >> 24) & 0xff;
  dst[1] = (iparg >> 16) & 0xff;
  dst[2] = (iparg >> 8) & 0xff;
  dst[3] = iparg & 0xff;

  int r = net_udp_send(dst, (uint16)sport, (uint16)dport, kbuf, len);
  if(kbuf)
    kmfree(kbuf);
  return r;
}

// Receive one UDP datagram into user buffer, optionally returning src ip/port.
// timeout_ticks: 0 block forever, >0 timeout after ticks, <0 non-blocking.
uint64
sys_udprecv(void)
{
  int port, maxlen, timeout;
  uint64 bufaddr, ipout, portout;
  argint(0, &port);
  argaddr(1, &bufaddr);
  argint(2, &maxlen);
  argaddr(3, &ipout);
  argaddr(4, &portout);
  argint(5, &timeout);

  if(maxlen <= 0 || bufaddr == 0)
    return -1;

  char *kbuf = (char *)kmalloc(maxlen);
  if(!kbuf)
    return -1;

  uint8 sip[4] = {0};
  uint16 sport = 0;
  int n = net_udp_recv((uint16)port, kbuf, maxlen, sip, &sport, timeout);
  if(n < 0){
    kmfree(kbuf);
    return -1;
  }

  if(copyout(myproc()->pagetable, bufaddr, kbuf, n) < 0){
    kmfree(kbuf);
    return -1;
  }
  if(ipout){
    uint32 sip_be = ((uint32)sip[0] << 24) | ((uint32)sip[1] << 16) |
                    ((uint32)sip[2] << 8) | (uint32)sip[3];
    if(copyout(myproc()->pagetable, ipout, (char *)&sip_be, sizeof(sip_be)) < 0){
      kmfree(kbuf);
      return -1;
    }
  }
  if(portout){
    if(copyout(myproc()->pagetable, portout, (char *)&sport, sizeof(sport)) < 0){
      kmfree(kbuf);
      return -1;
    }
  }

  kmfree(kbuf);
  return n;
}

// TCP syscalls
uint64
sys_tcpconnect(void)
{
  int iparg, dport, sport;
  argint(0, &iparg);
  argint(1, &dport);
  argint(2, &sport);
  uint8 dst[4];
  dst[0] = (iparg >> 24) & 0xff;
  dst[1] = (iparg >> 16) & 0xff;
  dst[2] = (iparg >> 8) & 0xff;
  dst[3] = iparg & 0xff;
  return net_tcp_connect(dst, (uint16)dport, (uint16)sport);
}

uint64
sys_tcpsend(void)
{
  int cid, len;
  uint64 bufaddr;
  argint(0, &cid);
  argaddr(1, &bufaddr);
  argint(2, &len);
  if(len < 0 || len > TCP_MAX_PAYLOAD)
    return -1;
  char *kbuf = 0;
  if(len > 0){
    kbuf = (char *)kmalloc(len);
    if(!kbuf)
      return -1;
    if(copyin(myproc()->pagetable, kbuf, bufaddr, len) < 0){
      kmfree(kbuf);
      return -1;
    }
  }
  int r = net_tcp_send(cid, kbuf, len);
  if(kbuf)
    kmfree(kbuf);
  return r;
}

uint64
sys_tcprecv(void)
{
  int cid, maxlen, timeout;
  uint64 bufaddr;
  argint(0, &cid);
  argaddr(1, &bufaddr);
  argint(2, &maxlen);
  argint(3, &timeout);
  if(maxlen <= 0 || bufaddr == 0)
    return -1;
  char *kbuf = (char *)kmalloc(maxlen);
  if(!kbuf)
    return -1;
  int n = net_tcp_recv(cid, kbuf, maxlen, timeout);
  if(n < 0){
    kmfree(kbuf);
    return -1;
  }
  if(copyout(myproc()->pagetable, bufaddr, kbuf, n) < 0){
    kmfree(kbuf);
    return -1;
  }
  kmfree(kbuf);
  return n;
}

uint64
sys_tcpclose(void)
{
  int cid;
  argint(0, &cid);
  return net_tcp_close(cid);
}
