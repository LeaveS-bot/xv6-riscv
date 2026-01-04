#pragma once
#include "types.h"

// 用户态可见的 PTE 标志位（保持与 kernel/riscv.h 一致），用于调试/实验输出。
#define VM_PTE_V   (1L << 0)
#define VM_PTE_R   (1L << 1)
#define VM_PTE_W   (1L << 2)
#define VM_PTE_X   (1L << 3)
#define VM_PTE_U   (1L << 4)
#define VM_PTE_G   (1L << 5)
#define VM_PTE_A   (1L << 6)
#define VM_PTE_D   (1L << 7)
#define VM_PTE_COW (1L << 8)

// vmmapinfo(): 查询当前进程地址空间中某个虚拟地址所在页的映射信息。
// - va/pa 为页对齐地址（va 向下取整到 PGSIZE）。
// - flags 为 PTE_FLAGS(*pte)。
// - cow_ref 为该物理页的 COW 引用计数（zero_page 可能为 0）。
// - present=0 表示未映射或非法。
struct vmmapinfo {
  uint64 va;
  uint64 pa;
  uint64 flags;
  int cow_ref;
  int present;
  int is_zero;
};

