// Simple SLAB allocator backed by buddy pages.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "defs.h"
#include "slab.h"

struct slab {
  struct slab *next;
  void *freelist;
  uint16 inuse;
  uint16 total;
  struct kmem_cache *cache;
};

struct kmem_cache {
  char name[16];
  uint objsize;
  uint align;
  struct spinlock lock;
  struct slab *partial;
  struct slab *full;
  struct slab *empty;
};

static struct kmem_cache caches[] = {
  { "c-16", 16, 16 },
  { "c-32", 32, 16 },
  { "c-64", 64, 16 },
  { "c-128", 128, 16 },
  { "c-256", 256, 16 },
  { "c-512", 512, 16 },
  { "c-1024", 1024, 16 },
  { "c-2048", 2048, 16 },
};

static int ncaches = sizeof(caches)/sizeof(caches[0]);
static struct {
  struct spinlock lock;
  uint64 slab_pages;
  uint64 slab_objs;
} slab_stat;

static inline uint
align_up(uint x, uint a)
{
  return (x + a - 1) & ~(a - 1);
}

struct big_hdr {
  uint32 magic;
  uint8 order;
  uint8 pad[7];
};

#define BIG_MAGIC 0xB16A110Cu

static struct slab*
new_slab(struct kmem_cache *c)
{
  char *page = (char*)kalloc();
  if(page == 0)
    return 0;
  struct slab *s = (struct slab*)page;
  s->next = 0;
  s->freelist = 0;
  s->inuse = 0;
  s->cache = c;

  uint off = align_up(sizeof(struct slab), c->align);
  uint avail = PGSIZE - off;
  if(avail < c->objsize){
    kfree(page);
    return 0;
  }
  uint total = avail / c->objsize;
  s->total = total;
  acquire(&slab_stat.lock);
  slab_stat.slab_pages++;
  release(&slab_stat.lock);

  // Build freelist
  char *obj = page + off;
  for(uint i = 0; i < total; i++){
    *(void**)obj = s->freelist;
    s->freelist = obj;
    obj += c->objsize;
  }

  return s;
}

static void
slab_release(struct slab *s)
{
  kfree((void*)s);
}

void
slab_init(void)
{
  initlock(&slab_stat.lock, "slabstat");
  slab_stat.slab_pages = 0;
  slab_stat.slab_objs = 0;
  for(int i = 0; i < ncaches; i++){
    initlock(&caches[i].lock, caches[i].name);
    caches[i].partial = 0;
    caches[i].full = 0;
    caches[i].empty = 0;
  }
}

static struct kmem_cache*
pick_cache(int size)
{
  for(int i = 0; i < ncaches; i++){
    if(size <= (int)caches[i].objsize)
      return &caches[i];
  }
  return 0;
}

static void*
cache_alloc(struct kmem_cache *c)
{
  acquire(&c->lock);
  struct slab *s = c->partial;
  if(s == 0){
    s = c->empty;
    if(s){
      c->empty = s->next;
    } else {
      release(&c->lock);
      s = new_slab(c);
      if(s == 0)
        return 0;
      acquire(&c->lock);
    }
    s->next = c->partial;
    c->partial = s;
  }

  void *obj = s->freelist;
  if(obj == 0){
    release(&c->lock);
    return 0;
  }
  s->freelist = *(void**)obj;
  s->inuse++;
  acquire(&slab_stat.lock);
  slab_stat.slab_objs++;
  release(&slab_stat.lock);

  // move to full if exhausted
  if(s->freelist == 0){
    // detach from partial
    c->partial = s->next;
    s->next = c->full;
    c->full = s;
  }
  release(&c->lock);
  return obj;
}

static void
cache_free(struct kmem_cache *c, void *p)
{
  struct slab *s = (struct slab*)((uint64)p & ~(PGSIZE-1));
  acquire(&c->lock);

  // try to find slab in lists (partial or full or empty)
  struct slab **lists[3] = { &c->partial, &c->full, &c->empty };
  int found = 0;
  for(int li = 0; li < 3 && !found; li++){
    struct slab **head = lists[li];
    struct slab *prev = 0, *cur = *head;
    while(cur){
      if(cur == s){
        found = 1;
        // detach if needed
        if(li != 0){ // not already in partial
          if(prev) prev->next = cur->next;
          else *head = cur->next;
          // push to partial for bookkeeping
          cur->next = c->partial;
          c->partial = cur;
        }
        break;
      }
      prev = cur;
      cur = cur->next;
    }
  }

  if(!found){
    release(&c->lock);
    panic("kmfree bad slab");
  }

  // put object back
  *(void**)p = s->freelist;
  s->freelist = p;
  s->inuse--;
  acquire(&slab_stat.lock);
  slab_stat.slab_objs--;
  release(&slab_stat.lock);

  // if slab becomes empty, release it to buddy to limit footprint
  if(s->inuse == 0){
    // detach from partial head
    struct slab *head = c->partial;
    if(head == s){
      c->partial = s->next;
    } else {
      struct slab *prev = head;
      while(prev && prev->next != s) prev = prev->next;
      if(prev) prev->next = s->next;
    }
    release(&c->lock);
    slab_release(s);
    acquire(&slab_stat.lock);
    slab_stat.slab_pages--;
    release(&slab_stat.lock);
    return;
  }

  release(&c->lock);
}

void*
kmalloc(int size)
{
  if(size <= 0)
    return 0;
  struct kmem_cache *c = pick_cache(size);
  if(c){
    void *p = cache_alloc(c);
    if(p)
      return p;
  }

  // fall back to buddy for large or cache-miss allocations
  int need = align_up(size, PGSIZE);
  int order = 0;
  while((1 << order) * PGSIZE < need && order < 31)
    order++;
  char *base = (char*)alloc_pages(order);
  if(base == 0)
    return 0;
  struct big_hdr *h = (struct big_hdr*)base;
  h->magic = BIG_MAGIC;
  h->order = order;
  char *ret = base + align_up(sizeof(struct big_hdr), 16);
  return ret;
}

void
kmfree(void *p)
{
  if(p == 0)
    return;
  char *base = (char*)PGROUNDDOWN((uint64)p);
  struct big_hdr *bh = (struct big_hdr*)base;
  if(bh->magic == BIG_MAGIC){
    free_pages(base, bh->order);
    return;
  }

  // check if belongs to a small cache (assumes slab header at page start)
  struct slab *s = (struct slab*)base;
  struct kmem_cache *c = s->cache;
  // sanity: if cache pointer looks valid, free via cache; otherwise assume buddy
  int is_small = 0;
  for(int i = 0; i < ncaches; i++){
    if(c == &caches[i]){
      is_small = 1;
      break;
    }
  }
  if(is_small){
    cache_free(c, p);
  } else {
    kfree(base);
  }
}

void
slab_stats(uint64 *pages, uint64 *objs)
{
  acquire(&slab_stat.lock);
  *pages = slab_stat.slab_pages;
  *objs = slab_stat.slab_objs;
  release(&slab_stat.lock);
}
