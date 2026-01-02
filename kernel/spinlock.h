// Simple include guard to prevent duplicate definitions //史方荣改的
#ifndef SPINLOCK_H
#define SPINLOCK_H

#include "types.h" //史方荣改的：需要 uint 定义
#include "riscv.h" //史方荣改的：需要结构声明

// Mutual exclusion lock.
struct spinlock {
  uint locked;       // Is the lock held?

  // For debugging:
  char *name;        // Name of lock.
  struct cpu *cpu;   // The cpu holding the lock.
};

#endif // SPINLOCK_H
