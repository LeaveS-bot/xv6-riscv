// 简易页面缓存接口 //史方荣改的
#pragma once
#include "types.h"

struct vnode;

void  pagecache_init(void);                                   //史方荣改的：初始化缓存
int   pagecache_read(struct vnode *vn, int user, uint64 dst,
                     uint off, uint n);                       //史方荣改的：通过缓存读
int   pagecache_write(struct vnode *vn, int user, uint64 src,
                      uint off, uint n);                      //史方荣改的：通过缓存写（写透）
void  pagecache_invalidate(struct vnode *vn);                 //史方荣改的：失效某 vnode 的缓存
int   pagecache_reclaim(int target);                          // 释放缓存页数量
void  pagecache_stats(uint64 *hits, uint64 *misses, uint64 *evicted); // 调试统计
