// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

// Hash-bucket optimized buffer cache: LRU free list + hash table.
// Maintains original sleeplock semantics for callers.
struct {
  struct spinlock lock;
  struct buf *buf;
  struct buf head;                 // MRU/LRU list head (circular)
  // Simple fixed-size hash buckets; choose a small prime or power-of-two-1.
  // 31 buckets gives decent spread for small NBUF.
  #define NBUCKET 31
  struct buf *buckets[NBUCKET];    // per-bucket singly-linked chains via hash_next
} bcache;

static inline int
hashfn(uint dev, uint blockno)
{
  return (blockno ^ dev) % NBUCKET;
}

static void
hash_insert(struct buf *b)
{
  int h = hashfn(b->dev, b->blockno);
  b->hash_next = bcache.buckets[h];
  bcache.buckets[h] = b;
}

static void
hash_remove(struct buf *b)
{
  int h = hashfn(b->dev, b->blockno);
  struct buf *prev = 0, *cur = bcache.buckets[h];
  while(cur){
    if(cur == b){
      if(prev) prev->hash_next = cur->hash_next; else bcache.buckets[h] = cur->hash_next;
      b->hash_next = 0;
      return;
    }
    prev = cur;
    cur = cur->hash_next;
  }
}

static struct buf *
hash_lookup(uint dev, uint blockno)
{
  int h = hashfn(dev, blockno);
  for(struct buf *b = bcache.buckets[h]; b; b = b->hash_next){
    if(b->dev == dev && b->blockno == blockno)
      return b;
  }
  return 0;
}

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");

  // Create linked list of buffers
  bcache.head.prev = &bcache.head;
  bcache.head.next = &bcache.head;
  int bytes = sizeof(struct buf) * NBUF;
  int order = 0;
  while(((1 << order) * PGSIZE) < bytes)
    order++;
  bcache.buf = alloc_pages(order);
  if(bcache.buf == 0)
    panic("binit alloc");
  memset(bcache.buf, 0, bytes);
  for(int i = 0; i < NBUCKET; i++)
    bcache.buckets[i] = 0;
  for(b = bcache.buf; b < bcache.buf+NBUF; b++){
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    initsleeplock(&b->lock, "buffer");
    b->hash_next = 0;
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;

  acquire(&bcache.lock);

  // try hash table lookup first
  if((b = hash_lookup(dev, blockno)) != 0){
    b->refcnt++;
    release(&bcache.lock);
    acquiresleep(&b->lock);
    return b;
  }

  // Not cached.
  // Recycle the least recently used (LRU) unused buffer.
  for(b = bcache.head.prev; b != &bcache.head; b = b->prev){
    if(b->refcnt == 0) {
      // remove old hash mapping if any
      if(b->valid)
        hash_remove(b);
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      // insert into hash under new key
      acquire(&bcache.lock);
      hash_insert(b);
      release(&bcache.lock);
      return b;
    }
  }
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  acquire(&bcache.lock);
  b->refcnt--;
  if (b->refcnt == 0) {
    // no one is waiting for it.
    b->next->prev = b->prev;
    b->prev->next = b->next;
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }
  
  release(&bcache.lock);
}

void
bpin(struct buf *b) {
  acquire(&bcache.lock);
  b->refcnt++;
  release(&bcache.lock);
}

void
bunpin(struct buf *b) {
  acquire(&bcache.lock);
  b->refcnt--;
  release(&bcache.lock);
}
