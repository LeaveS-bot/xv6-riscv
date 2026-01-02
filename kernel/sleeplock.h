// Simple include guard to prevent duplicate definitions //史方荣改的
#ifndef SLEEPLOCK_H
#define SLEEPLOCK_H

#include "spinlock.h" //史方荣改的：需要 spinlock 定义

// Long-term locks for processes
struct sleeplock {
  uint locked;       // Is the lock held?
  struct spinlock lk; // spinlock protecting this sleep lock
  
  // For debugging:
  char *name;        // Name of lock.
  int pid;           // Process holding lock
};

#endif // SLEEPLOCK_H
