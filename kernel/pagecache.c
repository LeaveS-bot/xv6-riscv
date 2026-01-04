// 页面缓存，用 BSIZE 粒度缓存 vnode 数据页 //史方荣改的
#include "types.h"
#include "param.h"
#include "riscv.h"
#include "spinlock.h"
#include "defs.h"
#include "fs.h"
#include "vfs.h"
#include "pagecache.h"

#define NPCACHE 64  // 页面缓存项数量 //史方荣改的

struct pcpage {
  struct spinlock lock;   // 保护本页
  struct vnode *vn;       // 归属 vnode
  uint idx;               // 页号 = offset/BSIZE
  int valid;              // 是否已填充
  uint64 stamp;           // LRU 时间戳
  char *data;             // 动态分配的数据页
};

static struct {
  struct spinlock lock;   // 保护元数据与替换
  struct pcpage pages[NPCACHE];
  uint64 clock;
  uint64 hits;
  uint64 misses;
  uint64 evicted;
} pcache;

void
pagecache_init(void)
{
  initlock(&pcache.lock, "pcache");
  for(int i = 0; i < NPCACHE; i++){
    initlock(&pcache.pages[i].lock, "pcpage");
    pcache.pages[i].vn = 0;
    pcache.pages[i].idx = 0;
    pcache.pages[i].valid = 0;
    pcache.pages[i].stamp = 0;
    pcache.pages[i].data = 0;
  }
  pcache.clock = 0;
}

static inline uint64
pc_stamp(void)
{
  return __sync_add_and_fetch(&pcache.clock, 1);
}

// 在缓存中找到 (vn, idx)，若不存在选择牺牲页；返回时持有页锁 //史方荣改的
static struct pcpage*
pc_grab(struct vnode *vn, uint idx)
{
  struct pcpage *victim = 0;
  acquire(&pcache.lock);
  for(int i = 0; i < NPCACHE; i++){
    struct pcpage *p = &pcache.pages[i];
    if(p->valid && p->vn == vn && p->idx == idx){
      victim = p;
      pcache.hits++;
      break;
    }
  }
  if(victim){
    acquire(&victim->lock);
    release(&pcache.lock);
    return victim;
  }

  // 选择空闲或最旧的页
  victim = &pcache.pages[0];
  for(int i = 0; i < NPCACHE; i++){
    struct pcpage *p = &pcache.pages[i];
    if(!p->valid){
      victim = p;
      break;
    }
    if(p->stamp < victim->stamp)
      victim = p;
  }
  acquire(&victim->lock);
  // 重新绑定
  victim->vn = vn;
  victim->idx = idx;
  victim->valid = 0;
  pcache.misses++;
  release(&pcache.lock);
  return victim;
}

static int
pc_fill(struct pcpage *p)
{
  if(p->data == 0){
    p->data = kalloc();
    if(p->data == 0)
      return -1;
  }
  memset(p->data, 0, BSIZE);
  int r = p->vn->ops->readat(p->vn, 0, (uint64)p->data, p->idx * BSIZE, BSIZE);
  if(r < 0)
    return -1;
  if(r < BSIZE)
    memset(p->data + r, 0, BSIZE - r);
  p->valid = 1;
  p->stamp = pc_stamp();
  return 0;
}

int
pagecache_read(struct vnode *vn, int user, uint64 dst, uint off, uint n)
{
  uint done = 0;
  while(done < n){
    uint idx = (off + done) / BSIZE;
    uint poff = (off + done) % BSIZE;
    uint todo = BSIZE - poff;
    if(todo > n - done)
      todo = n - done;

    struct pcpage *p = pc_grab(vn, idx);
    if(!p->valid){
      if(pc_fill(p) < 0){
        release(&p->lock);
        return -1;
      }
    } else {
      p->stamp = pc_stamp();
    }

    if(either_copyout(user, dst + done, p->data + poff, todo) < 0){
      release(&p->lock);
      return -1;
    }
    release(&p->lock);
    done += todo;
  }
  return done;
}

int
pagecache_write(struct vnode *vn, int user, uint64 src, uint off, uint n)
{
  uint done = 0;
  while(done < n){
    uint idx = (off + done) / BSIZE;
    uint poff = (off + done) % BSIZE;
    uint todo = BSIZE - poff;
    if(todo > n - done)
      todo = n - done;

    struct pcpage *p = pc_grab(vn, idx);
    if(!p->valid){
      if(pc_fill(p) < 0){
        release(&p->lock);
        return -1;
      }
    }

    if(either_copyin(p->data + poff, user, src + done, todo) < 0){
      release(&p->lock);
      return -1;
    }
    p->stamp = pc_stamp();

    // 写透底层驱动
    if(vn->ops->writeat(vn, 0, (uint64)(p->data + poff), idx * BSIZE + poff, todo) < 0){
      release(&p->lock);
      return -1;
    }

    release(&p->lock);
    done += todo;
  }
  return done;
}

void
pagecache_invalidate(struct vnode *vn)
{
  acquire(&pcache.lock);
  for(int i = 0; i < NPCACHE; i++){
    struct pcpage *p = &pcache.pages[i];
    if(p->vn == vn && p->valid){
      acquire(&p->lock);
      p->valid = 0;
      p->vn = 0;
      if(p->data){
        kfree(p->data);
        p->data = 0;
      }
      release(&p->lock);
    }
  }
  release(&pcache.lock);
}

// CLOCK-like reclaim: free up to target cached pages; return reclaimed count.
int
pagecache_reclaim(int target)
{
  int reclaimed = 0;
  while(reclaimed < target){
    struct pcpage *victim = 0;
    uint64 oldest = ~0ULL;
    acquire(&pcache.lock);
    for(int i = 0; i < NPCACHE; i++){
      struct pcpage *p = &pcache.pages[i];
      if(p->valid && p->data && p->stamp < oldest){
        oldest = p->stamp;
        victim = p;
      }
    }
    if(victim)
      acquire(&victim->lock);
    release(&pcache.lock);
    if(victim == 0)
      break;
    if(!victim->valid || victim->data == 0){
      release(&victim->lock);
      break;
    }
    kfree(victim->data);
    victim->data = 0;
    victim->valid = 0;
    victim->vn = 0;
    reclaimed++;
    acquire(&pcache.lock);
    pcache.evicted++;
    release(&pcache.lock);
    release(&victim->lock);
  }
  return reclaimed;
}

void
pagecache_stats(uint64 *hits, uint64 *misses, uint64 *evicted)
{
  acquire(&pcache.lock);
  *hits = pcache.hits;
  *misses = pcache.misses;
  *evicted = pcache.evicted;
  release(&pcache.lock);
}
