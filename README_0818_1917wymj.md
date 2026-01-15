# 以下为本设计简略版的项目说明，详细的的项目报告请见根目录下的 ## 汤哥和10A的设计报告.pdf ##          


# 项目说明（基于 MIT xv6-riscv 的扩展与优化）

本工程在 MIT 版 `xv6-riscv` 的基础上做了较大范围的扩展：引入 VFS 抽象并支持 FAT32 作为根文件系统；重构内存管理（Buddy 伙伴系统 + SLAB 小对象分配器）；加入页面缓存与回收统计；扩展虚拟内存特性（COW、懒分配、共享零页、2MB 超页）；增加线程/调度与若干系统调用与用户工具。

下文按“功能点 → 设计思路 → 主要改动文件 → 使用方法/接口 → 已知限制 → TODO”组织，便于直接写入报告。

---

## 目录结构

- `kernel/`：内核源码（VFS/FAT32、内存管理、调度/线程、VM、syscall 等）
- `user/`：用户态程序与库（`sh`、`meminfo`、`pctool`、pthread 封装等）
- `mkfat32/`：FAT32 镜像生成工具
- `mkfs/`：xv6fs 镜像工具（原生）
- `fs_fat32.img`：FAT32 根镜像（可通过 Makefile 规则重建）

---

## 1) 文件系统：VFS + FAT32 根挂载

### 设计思路
- 原版 xv6 只有 xv6fs（inode + dirent + log），文件系统与系统调用耦合很深。
- 本工程引入最小化 VFS：用 `vnode` 表示“被引用/打开的文件对象”，用 `vops` 表示“该文件系统提供的方法表”（lookup/create/read/write/readdir/truncate/unlink/stat/put）。
- 上层（syscall/file/exec/proc/cwd）只依赖 vnode/vops，从而可以在 xv6fs 与 FAT32 间切换，未来也便于扩展更多 FS。

### 主要改动文件
- VFS 核心：`kernel/vfs.h`、`kernel/vfs.c`
- xv6fs 适配：`kernel/vfs_xv6.c`
- FAT32 驱动：`kernel/fat32.h`、`kernel/fat32.c`
- 根挂载与日志适配：`kernel/fs.c`、`kernel/log.c`
- syscall/文件/exec/cwd 统一走 vnode：`kernel/sysfile.c`、`kernel/file.c`、`kernel/exec.c`、`kernel/proc.c`、`kernel/proc.h`

### FAT32 功能点
- 支持短文件名（8.3）与长文件名（LFN）读写（简化 UTF-16LE：仅保留低字节）。
- 支持文件读/写/截断、目录创建/删除（含 LFN 链清理）。
- FSInfo 优化：维护 `free_count/next_free`，释放时回退 `next_free`；挂载时 FSInfo 不可信会重扫 FAT 并回写。
- 目录分配优化：一次性找连续空槽位用于写入 LFN+短名。
- 短名冲突处理：为长名生成唯一短名（`~n`）。

### 使用方法
- 运行原生 xv6fs（`fs.img`）：
  - `make qemu`
- 运行 FAT32 根（`fs_fat32.img`）：
  - `make -B fs_fat32.img`
  - `make qemu-f32`
#### 注意 如果在同一个终端下多次生成/删除 镜像文件后 make qemu爆出panic exec 请重启终端后再次make qemu 可以正常使用
---

## 2) 系统调用与用户态增强

### 2.1 文件类 syscall 扩展（面向 FAT32/VFS）

#### 设计思路
- 为支持 FAT32 更真实的文件语义与用户态工具，扩展定位/截断/带偏移 I/O 等 syscall。
- 内核实现统一走 vnode/vops + pagecache。

#### 主要改动文件
- syscall 号与分发表：`kernel/syscall.h`、`kernel/syscall.c`
- syscall 实现：`kernel/sysfile.c`
- 用户态封装：`user/user.h`、`user/usys.pl`
- 相关结构：`kernel/stat.h`、`kernel/fcntl.h`

#### 已实现 syscall
- `lseek`、`ftruncate`、`pread`、`pwrite`、`fsync`、`statfs`

### 2.2 shell 增强
- shell 支持简单 PATH 搜索（当前目录与根目录），提示符显示当前路径并随 `cd` 更新。
- 主要文件：`user/sh.c`

---

## 3) 缓存与 I/O：pagecache + bcache 优化

### 3.1 vnode 页面缓存（BSIZE 粒度）

#### 设计思路
- 将普通文件读写走 pagecache，减少重复磁盘 I/O。
- 缓存以 `(vnode, page_idx)` 为键；`vput()` 时失效该 vnode 缓存，避免悬挂引用。
- 在内存压力下，buddy 分配失败会触发 pagecache 回收（压力回收，不是完整页置换）。

#### 主要改动文件
- 缓存实现：`kernel/pagecache.h`、`kernel/pagecache.c`
- 接入点：`kernel/file.c`、`kernel/vfs.c`

#### 已实现能力
- `pagecache_read/pagecache_write`（写透）
- `pagecache_invalidate(vnode)`
- `pagecache_reclaim(n)`：按时间戳选最旧页释放（简化 CLOCK/LRU）
- 统计：`pagecache_stats(hits, misses, evicted)`

### 3.2 buffer cache（bcache）查找优化
- bcache 改为 LRU + hash table，提高 `bread` 命中查找效率，减少线性扫描。
- 主要文件：`kernel/bio.c`

---

## 4) 内存管理：Buddy + SLAB（含热点结构迁移）

### 4.1 Buddy 伙伴系统（物理页分配器）

#### 设计思路
- 原版 `kalloc/kfree` 用单链表，易碎片且不支持连续大块分配。
- 改为 Buddy：按 order 管理空闲块，支持拆分/合并；提供 `alloc_pages(order)` 供 SLAB/超页等使用。

#### 主要改动文件
- `kernel/kalloc.c`（buddy 实现、`kalloc/kfree`、`alloc_pages/free_pages`、`kmem_stats`）
- `kernel/defs.h`（接口声明）
- `kernel/meminfo.h`（统计结构）

### 4.2 SLAB 小对象分配器

#### 设计思路
- 内核中很多小对象频繁分配释放，页粒度分配浪费且碎片大。
- SLAB 按对象大小建立 cache（16~2048B），slab 空时归还页给 Buddy；同时维护统计。

#### 主要改动文件
- `kernel/slab.c`、`kernel/slab.h`
- 初始化：`kernel/main.c`
- 示例接入：`kernel/pipe.c`（pipe 结构改用 `kmalloc/kmfree`）

### 4.3 热点结构迁移（buf/file/vnode）

#### 设计思路
- `buf/file/vnode` 等为高频访问全局对象，且要求布局稳定。
- 这些结构改为启动时使用 `alloc_pages(order)` 分配（页对齐、连续），避免小对象分配器的头部偏移影响底层 I/O 或产生不可控对齐差异。

#### 主要改动文件
- bcache：`kernel/bio.c`
- file table：`kernel/file.c`
- vnode cache：`kernel/vfs.c`

---

## 5) 虚拟内存高级特性：COW/懒分配/共享零页/超页

### 5.1 Copy-on-Write fork
- `uvmcopy()` 改为 COW 映射，写缺页时复制物理页。
- 主要文件：`kernel/cow.c`、`kernel/vm.c`

### 5.2 懒分配 sbrk
- `sys_sbrk` 支持 eager/lazy 两种模式；lazy 增长仅扩大 `sz`，首次访问由 `vmfault()` 分配。
- 主要文件：`kernel/sysproc.c`、`kernel/vm.c`、`kernel/vm.h`、`user/ulib.c`

### 5.3 共享零页（zero-page + COW）
- 读缺页可先映射共享全零页为 COW，首次写入再私有化，降低内存压力。
- 主要文件：`kernel/vm.c`

### 5.4 2MB 超页（kernel mapping + 用户可控映射）
- 内核页表构建时对齐后尽量用 2MB 超页映射大段物理内存，减少 TLB 压力：`mappages_huge/kvmmap_huge`。
- 提供用户态 `maphuge(n)` syscall：在进程末尾对齐映射 `n` 个 2MB 超页（当前仅分配，不支持释放）。
- 主要文件：`kernel/vm.c`、`kernel/sysproc.c`、`kernel/syscall.h`、`user/user.h`、`user/usys.pl`

---

## 6) 调度与线程

### 6.1 调度器（MLFQ + 简易公平）
- 默认 MLFQ（多级反馈队列），也支持简单公平调度；由时钟 tick 触发抢占与队列调整。
- 主要文件：`kernel/proc.c`、`kernel/trap.c`、`kernel/proc.h`

### 6.2 线程（clone/join/thread_exit + pthread 封装）
- `clone/join/thread_exit` 共享地址空间；用户态提供简易 pthread 封装（`pthread_create/join` 等）。
- 主要文件：`kernel/clone.c`、`kernel/syscall.h`、`user/pthread.c`、`user/pthread.h`、`user/pthread_sync.c`
- futex 同步原语：内核实现 `futex`（等待/唤醒、哈希桶队列、可选超时），用户态 `pthread_sync.c` 基于 futex 实现 mutex/cond/rwlock/semaphore（“短暂自旋 + futex 阻塞”）。
  - 主要文件：`kernel/futex.c`、`kernel/syscall.h`、`user/futex.h`、`user/pthread_sync.c`

---

## 7) 调试/观测：syscall + 工具

### 7.1 meminfo（整体统计）
- syscall：`meminfo(struct meminfo*)`
- 工具：`meminfo`
- 输出：buddy 总页/空闲页、slab 页/对象、pagecache hits/misses/evicted
- 主要文件：`kernel/meminfo.h`、`kernel/kalloc.c`、`user/meminfo.c`

### 7.2 pagecache 调试（pcstat/pcreclaim）
- syscall：`pcstat(struct meminfo*)`、`pcreclaim(int n)`
- 工具：`pctool stats` / `pctool reclaim N`
- 主要文件：`kernel/pagecache.c`、`kernel/sysproc.c`、`user/pctool.c`

---

## 8) 构建与运行（Makefile / mkfat32）

### 8.1 Makefile 目标
- `fs_fat32.img`：生成 FAT32 根镜像（包含 `init/sh/ls/.../meminfo/pctool` 等）
- `qemu-f32`：使用 `fs_fat32.img` 启动
- 主要文件：`Makefile`

### 8.2 mkfat32 镜像工具
- 生成 64MB FAT32 镜像（SPC=2，保证与 `BSIZE=1024` 对齐），迭代计算 FAT 大小/对齐并写 BPB/FSInfo。
- 主要文件：`mkfat32/mkfat32.c`

---

## 9) 验证与测试程序（user/）
说明：这些程序用于验证你在 MIT xv6-riscv 基础上新增的 VM/COW、线程/同步、内存与文件系统行为。它们大多会打印 `OK` 或 `FAIL`。
### 9.1 线程/同步相关
- `pthread_test`：基础 pthread 功能验证（`clone/join/thread_exit` + 用户态封装）。
- `thread_sbrk`：验证线程共享地址空间下的 `sbrk` 行为（共享指针可见、写入可见）。
- `futex_stress`：验证 futex + pthread cond/mutex（含 timedwait）在多线程并发下的正确性。
- 主要文件：`kernel/futex.c`、`user/pthread*.c`、`user/thread_sbrk.c`、`user/futex_stress.c`
### 9.2 COW/VM 相关
- `cow_test`：fork 后写触发 COW，验证父子视图隔离。
- `cow_pressure`：连续 fork+写施压，验证 COW 不破坏父进程数据。
- 主要文件：`kernel/cow.c`、`kernel/vm.c`、`user/cow_test.c`、`user/cow_pressure.c`
### 9.3 缓存/内存观测
- `meminfo`：输出 buddy/slab/pagecache 统计。
- `pctool stats`：输出 pagecache 命中/未命中/回收计数。
- `pctool reclaim N`：手动回收 N 个 pagecache 缓存页。
### 9.4 如何运行
- xv6fs 镜像（`make qemu`）：通常可直接运行上述测试程序（它们在 `Makefile:UPROGS` 中编译打包）。
- FAT32 根镜像（`make qemu-f32`）：默认只打包了基础命令与 `meminfo/pctool`；如需在 FAT32 根下运行测试程序，可在 `Makefile` 的 `fs_fat32.img` 规则中追加映射（并使用短文件名目标名，避免 mkfat32 仅写短名带来的截断）。
---

## 已知限制（当前版本）

### FAT32/VFS
- FAT32 LFN 为简化实现：未覆盖全部非法字符/校验冲突/完整 Unicode。
- FAT32 无事务日志/崩溃恢复：断电可能留下孤立簇；仅做 FSInfo 简单维护与挂载时重扫。
- VFS 功能未齐全：未实现 `link/rename`；跨 FS 操作未定义；目录层级语义仍有简化。
- 启动偶发 `/init` 查找失败：观测到根目录 vnode 的 `first_cluster` 偶发变 0，当前在 `fat_lookup` 做防御性回退（根因仍待彻底定位）。

### 内存/缓存/回收
- buddy/slab 当前主要是全局锁，未做 per-CPU freelist 与更细粒度锁优化。
- pagecache 回收属于“压力回收”，仅回收文件缓存页，不回收匿名页/用户工作集；无 swap。
- `maphuge(n)` 只做分配映射，暂不支持释放/收缩；失败时未做完整回滚（TODO）。

### 线程/同步
- pthread 同步原语为简化实现（部分为自旋或占位），futex/cond_wait 等未完善。

---

## TODO（后续可做的方向）

### FAT32/VFS
- 彻底定位并修复根目录 `first_cluster` 偶发丢失问题（建议检查并发/内存破坏/结构体越界等）。
- 实现 `rename/link`、更完整的目录层级与 `..` 正确语义。
- 增加 FAT32 写入顺序的崩溃一致性策略（轻量日志或写序约束），或加入 fsck 工具。

### 内存管理
- buddy：per-CPU freelist、按阶锁、碎片统计与可视化。
- SLAB：专用 cache（proc/file/vnode/buf 等）与 SLUB 风格优化（per-CPU partial）。
- 更完整的页回收：引入匿名页/用户页置换策略（CLOCK/二次机会）、回收统计与调试命令。

### VM/超页
- `maphuge` 增加释放接口与失败回滚；支持按需/透明超页（THP）策略。
- 更完整的用户态虚拟内存 API（mmap/munmap/mprotect）。

### 可观测性与测试
- 增加更多自测：FAT32 LFN/截断/删除一致性测试、内存分配压力测试、回收正确性测试。
- 丰富 `meminfo/pcstat` 输出（命中率、回收原因、回收列表等），并提供可配置开关。

---

## 网络子系统近期优化总结

- 修改文件：`kernel/net.c`/`net.h`/`virtio_net.c`/`defs.h`/`syscall.h`/`syscall.c`/`sysproc.c`，`user/user.h`/`user/usys.pl`，`Makefile`。新建文件：`user/udp.c`、`user/tcp.c`。
- 目的与修复：修正 IP/ICMP 校验和端序、自动填充以太网最小帧长度、virtio-net 特性协商修正（避免设备拒绝），确保 ping/ARP 正常收发。
- 新增功能：实现 UDP 协议栈（校验和、端口队列、多端口收发、阻塞/超时接口）及对应 syscalls 与 `udp` 用户态工具；实现最小版 TCP 主动连接/收发/关闭（无重传/乱序处理），提供 syscalls 及 `tcp` 用户态工具。
- 驱动增强：virtio-net 发送/接收循环增加日志开关，MMIO 配置支持第二个 virtio 网卡 (`VIRTIO1`)，`net_tx` 自动做帧 padding。
- 构建集成：`Makefile` 将新用户程序打包进 FAT32 镜像，方便在 guest 内直接验证 UDP/TCP。 
