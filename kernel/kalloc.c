// Physical memory allocator with buddy system.
// Provides page-level alloc/free and multi-page alloc via orders.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"
#include "meminfo.h"
#include "slab.h"

extern char end[]; // first address after kernel.

struct run {
  struct run *next;
};

#define MAX_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)

// For each managed page, store the order when free; -1 when allocated.
static signed char page_order[MAX_PAGES];

static struct {
  struct spinlock lock;
  struct run *freelist[32]; // per-order free lists
  char *base;               // start of managed region
  int npages;               // total managed pages
  int max_order;            // highest order available
  uint64 free_pages;
} buddy;

static void freerange(void *pa_start, void *pa_end);
static void *buddy_alloc(int order);
static void buddy_free(void *pa, int order);

static inline int
addr2idx(void *pa)
{
  return ((char*)pa - buddy.base) / PGSIZE;
}

void
kinit()
{
  initlock(&buddy.lock, "kmem");
  for(int i = 0; i < 32; i++)
    buddy.freelist[i] = 0;
  for(int i = 0; i < MAX_PAGES; i++)
    page_order[i] = -1;

  buddy.base = (char*)PGROUNDUP((uint64)end);
  buddy.npages = ((uint64)PHYSTOP - (uint64)buddy.base) / PGSIZE;
  buddy.free_pages = 0;
  buddy.max_order = 0;
  while((1 << buddy.max_order) <= buddy.npages && buddy.max_order < 31)
    buddy.max_order++;
  buddy.max_order--;
  if(buddy.max_order < 0)
    panic("kinit: no memory");

  freerange(buddy.base, (void*)PHYSTOP);
}

static void
freerange(void *pa_start, void *pa_end)
{
  char *p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    buddy_free(p, 0);
}

static int
remove_from_free(int order, int idx)
{
  struct run **head = &buddy.freelist[order];
  struct run *prev = 0, *r = *head;
  char *target = buddy.base + (uint64)idx * PGSIZE;
  while(r && (char*)r != target){
    prev = r;
    r = r->next;
  }
  if(r == 0)
    return 0;
  if(prev)
    prev->next = r->next;
  else
    *head = r->next;
  return 1;
}

static void *
buddy_alloc(int order)
{
  if(order < 0 || order > buddy.max_order)
    return 0;

  acquire(&buddy.lock);
  int o;
  for(o = order; o <= buddy.max_order; o++){
    if(buddy.freelist[o])
      break;
  }
  if(o > buddy.max_order){
    release(&buddy.lock);
    // 尝试回收缓存页再重试
    pagecache_reclaim(1 << order);
    acquire(&buddy.lock);
    for(o = order; o <= buddy.max_order; o++){
      if(buddy.freelist[o])
        break;
    }
    if(o > buddy.max_order){
      release(&buddy.lock);
      return 0;
    }
  }

  struct run *r = buddy.freelist[o];
  buddy.freelist[o] = r->next;
  int idx = addr2idx(r);
  page_order[idx] = -1; // allocated
  buddy.free_pages -= (1ULL << o);

  while(o > order){
    o--;
    int buddy_idx = idx ^ (1 << o);
    struct run *br = (struct run*)(buddy.base + (uint64)buddy_idx * PGSIZE);
    br->next = buddy.freelist[o];
    buddy.freelist[o] = br;
    page_order[buddy_idx] = o;
  }

  uint64 bytes = ((uint64)PGSIZE) << order;
  memset((char*)r, 5, bytes); // fill with junk
  release(&buddy.lock);
  return (void*)r;
}

static void
buddy_free(void *pa, int order)
{
  if(order < 0 || order > buddy.max_order)
    panic("kfree bad order");
  if(((uint64)pa % PGSIZE) != 0)
    panic("kfree align");
  if(pa < (void*)buddy.base || (char*)pa >= buddy.base + (uint64)buddy.npages * PGSIZE)
    panic("kfree range");
  if((addr2idx(pa) & ((1 << order) - 1)) != 0)
    panic("kfree misalign");

  memset(pa, 1, ((uint64)PGSIZE) << order); // poison

  int idx = addr2idx(pa);

  acquire(&buddy.lock);
  if(page_order[idx] != -1)
    panic("kfree double");

  while(order < buddy.max_order){
    int buddy_idx = idx ^ (1 << order);
    if(buddy_idx >= buddy.npages)
      break;
    if(page_order[buddy_idx] != order)
      break;
    // buddy is free at same order; merge
    if(!remove_from_free(order, buddy_idx))
      break;
    page_order[buddy_idx] = -1;
    if(buddy_idx < idx)
      idx = buddy_idx;
    order++;
  }

  struct run *r = (struct run*)(buddy.base + (uint64)idx * PGSIZE);
  r->next = buddy.freelist[order];
  buddy.freelist[order] = r;
  page_order[idx] = order;
  buddy.free_pages += (1ULL << order);
  release(&buddy.lock);
}

// Public API: single-page alloc/free.
void *
kalloc(void)
{
  return buddy_alloc(0);
}

void
kfree(void *pa)
{
  buddy_free(pa, 0);
}

// Optional multi-page interface for larger allocations.
void *
alloc_pages(int order)
{
  return buddy_alloc(order);
}

void
free_pages(void *pa, int order)
{
  buddy_free(pa, order);
}

void
kmem_stats(struct meminfo *out)
{
  uint64 spages = 0, sobjs = 0;
  uint64 hits = 0, misses = 0, evict = 0;
  slab_stats(&spages, &sobjs);
  pagecache_stats(&hits, &misses, &evict);
  acquire(&buddy.lock);
  out->total_pages = buddy.npages;
  out->free_pages = buddy.free_pages;
  out->slab_pages = spages;
  out->slab_objects = sobjs;
  out->pc_hits = hits;
  out->pc_misses = misses;
  out->pc_evicted = evict;
  release(&buddy.lock);
}
