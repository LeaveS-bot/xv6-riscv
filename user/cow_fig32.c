#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/vmmapinfo.h"
#include "user/user.h"

static void
print_flags(uint64 flags)
{
  printf("%c%c%c%c%c%c",
         (flags & VM_PTE_V) ? 'V' : '-',
         (flags & VM_PTE_R) ? 'R' : '-',
         (flags & VM_PTE_W) ? 'W' : '-',
         (flags & VM_PTE_X) ? 'X' : '-',
         (flags & VM_PTE_U) ? 'U' : '-',
         (flags & VM_PTE_COW) ? 'C' : '-');
}

static void
dump_map(const char *who, void *addr)
{
  struct vmmapinfo mi;
  if(vmmapinfo(addr, &mi) < 0){
    printf("%s: vmmapinfo 失败\n", who);
    exit(1);
  }
  if(!mi.present){
    printf("%s: va=%p 未映射\n", who, addr);
    return;
  }
  printf("%s: va=%p page_va=%p pa=%p flags=%p [",
         who, addr, (void*)mi.va, (void*)mi.pa, (void*)mi.flags);
  print_flags(mi.flags);
  printf("] cow_ref=%d zero=%d\n", mi.cow_ref, mi.is_zero);
}

struct clone_args {
  char *p;
  int t2m_wfd; // thread -> main
  int m2t_rfd; // main -> thread
  const char *tag; // A 段可用
};

static void
thread_dump_and_exit(void *x)
{
  struct clone_args *a = (struct clone_args *)x;
  printf("  (thread) 进入：%s\n", a->tag);
  dump_map("  (thread)", a->p);
  // 通知主线程：打印已完成，避免输出互相穿插。
  if(a->t2m_wfd >= 0){
    char c = 'D';
    write(a->t2m_wfd, &c, 1);
  }
  thread_exit(0);
}

static void
thread_zero_cow(void *x)
{
  struct clone_args *a = (struct clone_args *)x;
  char c;

  // 线程侧：确认看到 main 已建立的 zero_page+COW 映射（clone 会把该映射拷贝过来）。
  printf("  (thread) 初始映射（应与主线程一致，通常为 zero_page+COW）：\n");
  dump_map("  (thread)", a->p);
  c = 'R';
  write(a->t2m_wfd, &c, 1);

  // 等主线程发指令开始写。
  if(read(a->m2t_rfd, &c, 1) != 1 || c != 'G'){
    printf("  (thread) 等待写入指令失败\n");
    thread_exit((void*)1);
  }

  printf("  (thread) 开始写入，触发 COW fault 并同步映射...\n");
  a->p[0] = 99;
  dump_map("  (thread after write)", a->p);
  printf("  (thread) 写入完成，p[0]=%d\n", a->p[0]);

  c = 'W';
  write(a->t2m_wfd, &c, 1);

  // 等主线程确认已截图/已观察，再退出（避免线程退出导致页被错误回收影响演示）。
  if(read(a->m2t_rfd, &c, 1) != 1 || c != 'E'){
    printf("  (thread) 等待退出指令失败\n");
    thread_exit((void*)1);
  }

  thread_exit(0);
}

static void *
ustack_alloc(void)
{
  char *stk = sbrk(PGSIZE);
  if(stk == SBRK_ERROR)
    return 0;
  return stk + PGSIZE; // 栈顶
}

int
main(int argc, char **argv)
{
  (void)argc; (void)argv;

  printf("COW 与线程组（tgroup）交互：clone 清理 COW + fault 后同步映射\n");
  printf("说明：分两段演示：\n");
  printf("A) clone 时清理非 zero_page 的 COW 标志（当该页已不再与其它进程共享时）。\n");
  printf("B) zero_page(COW) 写 fault 后，将新页映射同步到同组其它线程。\n\n");

  // -------- A) clone 清理 COW --------
  printf("=== A) clone 清理 COW（非 zero_page）===\n");

  char *p = sbrk(PGSIZE);
  if(p == SBRK_ERROR){
    printf("sbrk 失败\n");
    exit(1);
  }
  p[0] = 1;
  printf("[A1] fork 前：\n");
  dump_map("main(before fork)", p);

  int pid = fork();
  if(pid < 0){
    printf("fork 失败\n");
    exit(1);
  }
  if(pid == 0){
    // 子进程不写，只退出，让父进程最终只剩自己持有该物理页（ref=1）。
    exit(0);
  }
  wait(0);

  printf("[A2] 子进程退出后：该页通常 ref=1，但仍可能保持 COW/只读标志\n");
  dump_map("main(after fork+wait)", p);

  struct clone_args a1;
  a1.p = p;
  int a1pipe[2];
  if(pipe(a1pipe) < 0){
    printf("pipe 失败\n");
    exit(1);
  }
  a1.t2m_wfd = a1pipe[1];
  a1.m2t_rfd = -1;
  a1.tag = "clone 后（用于观察 COW 是否被清理）";
  void *stack1 = ustack_alloc();
  if(stack1 == 0){
    printf("分配线程栈失败\n");
    exit(1);
  }
  int tid1 = clone(thread_dump_and_exit, &a1, stack1);
  if(tid1 < 0){
    printf("clone 失败\n");
    exit(1);
  }

  // 等线程打印完，保证输出不穿插，再打印主线程视角。
  char ack;
  read(a1pipe[0], &ack, 1);
  close(a1pipe[0]);
  close(a1pipe[1]);
  join(tid1, 0);
  printf("[A3] clone 完成后（主线程视角）：\n");
  dump_map("main(after clone+join)", p);
  printf("\n");

  // -------- B) zero_page COW fault 同步映射 --------
  printf("=== B) zero_page 写 fault 后同步映射到同组线程 ===\n");

  char *q = sbrklazy(PGSIZE);
  if(q == SBRK_ERROR){
    printf("sbrklazy 失败\n");
    exit(1);
  }

  // 先由主线程触发一次“读 fault”，建立 zero_page + COW 映射，
  // 这样 clone 会把该映射带给新线程，演示更直观。
  int q0 = q[0];
  printf("[B1] 主线程首次读取 q[0]=%d（触发读 fault -> zero_page+COW）\n", q0);
  printf("[B1] 主线程建立 zero_page+COW 映射后：\n");
  dump_map("main(initial)", q);

  int t2m[2], m2t[2];
  if(pipe(t2m) < 0 || pipe(m2t) < 0){
    printf("pipe 失败\n");
    exit(1);
  }

  struct clone_args a2;
  a2.p = q;
  a2.t2m_wfd = t2m[1];
  a2.m2t_rfd = m2t[0];
  a2.tag = 0;

  void *stack2 = ustack_alloc();
  if(stack2 == 0){
    printf("分配线程栈失败\n");
    exit(1);
  }
  int tid2 = clone(thread_zero_cow, &a2, stack2);
  if(tid2 < 0){
    printf("clone 失败\n");
    exit(1);
  }

  // 等线程把“初始映射”打印完，再继续，避免输出穿插。
  char msg;
  if(read(t2m[0], &msg, 1) != 1 || msg != 'R'){
    printf("主线程等待线程 ready 失败\n");
    exit(1);
  }

  printf("[B2] 让子线程写入（触发 COW fault）...\n");
  msg = 'G';
  write(m2t[1], &msg, 1);

  if(read(t2m[0], &msg, 1) != 1 || msg != 'W'){
    printf("主线程等待线程 write 完成失败\n");
    exit(1);
  }

  printf("[B3] 子线程写入后（主线程应看到同步后的新 pa/flags，且 q[0] 可见）：\n");
  dump_map("main(after thread write)", q);
  printf("main read q[0]=%d\n", q[0]);

  // 允许线程退出（便于演示时控制时序）。
  msg = 'E';
  write(m2t[1], &msg, 1);

  close(t2m[0]); close(t2m[1]);
  close(m2t[0]); close(m2t[1]);

  join(tid2, 0);

  exit(0);
}
