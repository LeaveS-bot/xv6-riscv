#pragma once
#include "types.h"

struct meminfo {
  uint64 total_pages;
  uint64 free_pages;
  uint64 slab_pages;
  uint64 slab_objects;
  uint64 pc_hits;
  uint64 pc_misses;
  uint64 pc_evicted;
};
