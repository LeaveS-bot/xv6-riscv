项目说明（史方荣改的）
----------------------

已实现的功能
- 简易 VFS 抽象：`kernel/vfs.[ch]`，统一封装 xv6fs 与 FAT32。
- FAT32 驱动读写：`kernel/fat32.c`，支持 8.3 短文件名与长文件名（LFN 读写）、目录创建/删除（含 LFN 链清理）、文件读写/截断，根挂载优先。
- FAT32 镜像工具：`mkfat32/mkfat32.c`，生成与 xv6 BSIZE=1024 对齐的镜像；新增 `make -B fs_fat32.img` 规则及 `make qemu-f32` 启动。
- 日志适配：FAT32 挂载时调用 `initlog_disabled()`，避免 begin_op/end_op 卡住（`kernel/log.c`、`kernel/fs.c`）。
- 系统调用改造：文件接口全部走 vnode（`kernel/file.c`、`kernel/sysfile.c`、`kernel/exec.c`、`kernel/proc.c` 等）。
- 用户态增强：
  - shell 支持简单 PATH 搜索（当前目录与根目录）并在提示符显示当前路径（`user/sh.c`）。
  - 目录读取通过 `readdir` 兼容 FAT32（`kernel/file.c` 调整）。
- FSInfo/分配优化：记录 `free_count/next_free`，释放回退 next_free，分配/释放后写回 FSInfo；目录分配支持一次获取连续槽位以写入 LFN+短名。
- 短名冲突处理：长名自动生成唯一短名（`~n`），避免目录内短名碰撞。
- 简易一致性/恢复：
  - 挂载时重扫 FAT 统计 free_count/next_free（fsinfo 不可信时），并写回 FSInfo。
  - FSInfo 读写按 512B 偏移避免覆盖 BPB，分配/释放同步更新 free_count/next_free。
  - mkfat32 工具迭代计算 FAT 大小/对齐，正确填写 BPB（reserved=32, fats=1, root_cluster=2, fsinfo=1），避免根目录偏移错误。

主要改动的文件
- 内核：`kernel/vfs.[ch]`、`kernel/vfs_xv6.c`、`kernel/fat32.[ch]`、`kernel/fs.c`、`kernel/log.c`、`kernel/file.c`、`kernel/sysfile.c`、`kernel/exec.c`、`kernel/proc.c`、`kernel/Makefile`。
- 工具：`mkfat32/mkfat32.c`。
- 用户态：`user/sh.c`（PATH 搜索+提示符）。

使用方式
- 生成镜像并启动 FAT32 根：
  - `make -B fs_fat32.img`
  - `make qemu-f32`
- Shell 提示符显示当前目录，命令可直接用 `ls`/`mkdir` 等（会尝试当前目录与 `/`）。绝对路径仍可用。

已知限制
- FAT32 长文件名实现为基本版：未做校验冲突/非法字符全面处理；特殊字符仍建议避免。
- FAT32 无日志/崩溃恢复；写入顺序未做事务化，崩溃可能留下孤立簇；FSInfo 仅简单更新，未做 fsck。
- 未实现硬链接；用户态 PATH 仅尝试当前目录和根目录。
- 仅支持单块磁盘、单分区作为根；控制台文件在 init 阶段仍通过特判虚拟打开。
