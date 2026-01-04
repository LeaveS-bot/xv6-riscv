// Simple SLAB allocator interface (backed by buddy allocator)
#pragma once

void  slab_init(void);
void* kmalloc(int size);
void  kmfree(void *p);
void  slab_stats(uint64 *pages, uint64 *objs);
