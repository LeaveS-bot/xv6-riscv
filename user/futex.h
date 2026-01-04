#pragma once
#include "kernel/types.h"

// 简化版 futex 操作码/标志
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_PRIVATE_FLAG 128

struct timespec {
  long tv_sec;
  long tv_nsec;
};

int futex(void *uaddr, int op, int val, const struct timespec *timeout, void *uaddr2, int val3);
