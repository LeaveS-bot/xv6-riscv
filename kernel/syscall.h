// System call numbers
#define SYS_fork    1
#define SYS_exit    2
#define SYS_wait    3
#define SYS_pipe    4
#define SYS_read    5
#define SYS_kill    6
#define SYS_exec    7
#define SYS_fstat   8
#define SYS_chdir   9
#define SYS_dup    10
#define SYS_getpid 11
#define SYS_sbrk   12
#define SYS_pause  13
#define SYS_uptime 14
#define SYS_open   15
#define SYS_write  16
#define SYS_mknod  17
#define SYS_unlink 18
#define SYS_link   19
#define SYS_mkdir  20
#define SYS_close  21
// futex/threads
#define SYS_futex  22
#define SYS_clone  23
#define SYS_join   24
#define SYS_thread_exit 25
// FAT32/VFS extended syscalls move up remain
#define SYS_lseek  26    //史方荣改的：新增文件偏移调整
#define SYS_ftruncate 27 //史方荣改的：裁剪文件
#define SYS_pread  28    //史方荣改的：带偏移读
#define SYS_pwrite 29    //史方荣改的：带偏移写
#define SYS_fsync  30    //史方荣改的：同步
#define SYS_statfs 31    //史方荣改的：文件系统信息
#define SYS_meminfo 32   // 内存统计
#define SYS_maphuge 33   // 简单 2MB 大页映射
#define SYS_pcstat 34    // 页面缓存统计
#define SYS_pcreclaim 35 // 手动回收页面缓存
#define SYS_schedctl 36  // 运行时调度策略切换
#define SYS_vmmapinfo 37 // 虚拟地址映射信息（调试/实验）
#define SYS_netping 38   // 简易 ICMP ping
#define SYS_udpsend 39   // UDP 发送
#define SYS_udprecv 40   // UDP 接收
#define SYS_tcpconnect 41 // TCP 连接 (主动)
#define SYS_tcpsend    42 // TCP 发送
#define SYS_tcprecv    43 // TCP 接收
#define SYS_tcpclose   44 // TCP 关闭
