struct buf;
struct context;
struct file;
struct inode;
struct mbuf;
struct pipe;
struct proc;
struct spinlock;
struct sleeplock;
struct stat;
struct superblock;
struct meminfo;
extern char *zero_page;

// bio.c
void            binit(void);
struct buf*     bread(uint, uint);
void            brelse(struct buf*);
void            bwrite(struct buf*);
void            bpin(struct buf*);
void            bunpin(struct buf*);

// console.c
void            consoleinit(void);
void            consoleintr(int);
void            consputc(int);

// exec.c
int             kexec(char*, char**);

// file.c
struct file*    filealloc(void);
void            fileclose(struct file*);
struct file*    filedup(struct file*);
void            fileinit(void);
int             fileread(struct file*, uint64, int n);
int             filestat(struct file*, uint64 addr);
int             filewrite(struct file*, uint64, int n);

// fs.c
void            fsinit(int);
int             dirlink(struct inode*, char*, uint);
struct inode*   dirlookup(struct inode*, char*, uint*);
struct inode*   ialloc(uint, short);
struct inode*   idup(struct inode*);
struct inode*   iget(uint, uint); //史方荣改的：导出 iget
void            iinit();
void            ilock(struct inode*);
void            iput(struct inode*);
void            iunlock(struct inode*);
void            iunlockput(struct inode*);
void            iupdate(struct inode*);
int             namecmp(const char*, const char*);
struct inode*   namei(char*);
struct inode*   nameiparent(char*, char*);
int             readi(struct inode*, int, uint64, uint, uint);
void            stati(struct inode*, struct stat*);
int             writei(struct inode*, int, uint64, uint, uint);
void            itrunc(struct inode*);
void            ireclaim(int);

// kalloc.c
void*           kalloc(void);
void            kfree(void *);
void*           alloc_pages(int order);
void            free_pages(void *pa, int order);
void            slab_init(void);
void*           kmalloc(int size);
void            kmfree(void *p);
void            kmem_stats(struct meminfo *out);
void            kinit(void);

// log.c
void            initlog(int, struct superblock*);
void            initlog_disabled(void); //史方荣改的：禁用日志
void            log_write(struct buf*);
void            begin_op(void);
void            end_op(void);

// pipe.c
int             pipealloc(struct file**, struct file**);
void            pipeclose(struct pipe*, int);
int             piperead(struct pipe*, uint64, int);
int             pipewrite(struct pipe*, uint64, int);

// printf.c
int             printf(char*, ...) __attribute__ ((format (printf, 1, 2)));
void            panic(char*) __attribute__((noreturn));
void            printfinit(void);

// proc.c
int             cpuid(void);
void            kexit(int);
int             kfork(void);
int             growproc(int);
void            proc_mapstacks(pagetable_t);
pagetable_t     proc_pagetable(struct proc *);
void            proc_freepagetable(pagetable_t, uint64);
int             kkill(int);
int             killed(struct proc*);
void            setkilled(struct proc*);
struct cpu*     mycpu(void);
struct proc*    myproc();
void            procinit(void);
void            scheduler(void) __attribute__((noreturn));
void            sched(void);
void            sleep(void*, struct spinlock*);
void            userinit(void);
int             kwait(uint64);
void            wakeup(void*);
void            yield(void);
int             either_copyout(int user_dst, uint64 dst, void *src, uint64 len);
int             either_copyin(void *dst, int user_src, uint64 src, uint64 len);
void            procdump(void);
void            sched_tick(void); //史方荣改的：调度时钟钩子
void            sched_on_wakeup(struct proc *p);
int             sched_set_policy(int pol);
int             sched_get_policy(void);
// thread-group aware sz helpers
uint64          getprocsz(struct proc *p);
void            setprocsz(struct proc *p, uint64 sz);

// swtch.S
void            swtch(struct context*, struct context*);

// spinlock.c
void            acquire(struct spinlock*);
int             holding(struct spinlock*);
void            initlock(struct spinlock*, char*);
void            release(struct spinlock*);
void            push_off(void);
void            pop_off(void);

// sleeplock.c
void            acquiresleep(struct sleeplock*);
void            releasesleep(struct sleeplock*);
int             holdingsleep(struct sleeplock*);
void            initsleeplock(struct sleeplock*, char*);

// string.c
int             memcmp(const void*, const void*, uint);
void*           memmove(void*, const void*, uint);
void*           memset(void*, int, uint);
char*           safestrcpy(char*, const char*, int);
int             strlen(const char*);
int             strncmp(const char*, const char*, uint);
char*           strncpy(char*, const char*, int);

// syscall.c
void            argint(int, int*);
int             argstr(int, char*, int);
void            argaddr(int, uint64 *);
int             fetchstr(uint64, char*, int);
int             fetchaddr(uint64, uint64*);
void            syscall();

// trap.c
extern uint     ticks;
void            trapinit(void);
void            trapinithart(void);
extern struct spinlock tickslock;
void            prepare_return(void);

// uart.c
void            uartinit(void);
void            uartintr(void);
void            uartwrite(char [], int);
void            uartputc_sync(int);
int             uartgetc(void);

// net.c / virtio_net.c
void            net_init(void);
int             net_tx(struct mbuf *m);
void            net_rx(struct mbuf *m);
const uint8 *   net_mac(void);
const uint8 *   net_ip(void);
void            net_set_hwaddr(const uint8 mac[6]);
int             net_send_ping(const uint8 ip[4]);
int             net_udp_send(const uint8 dst_ip[4], uint16 sport, uint16 dport, const char *payload, int len);
int             net_udp_recv(uint16 port, char *buf, int maxlen, uint8 src_ip[4], uint16 *src_port, int timeout_ticks);
int             net_tcp_connect(const uint8 dst_ip[4], uint16 dport, uint16 sport);
int             net_tcp_send(int cid, const char *buf, int len);
int             net_tcp_recv(int cid, char *buf, int maxlen, int timeout_ticks);
int             net_tcp_close(int cid);
void            virtio_net_init(uint8 mac_out[6]);
int             virtio_net_send(struct mbuf *m);
void            virtio_net_intr(void);
void            virtio_net_poll(void);

// vm.c
void            kvminit(void);
void            kvminithart(void);
void            kvmmap(pagetable_t, uint64, uint64, uint64, int);
void            kvmmap_huge(pagetable_t, uint64, uint64, uint64, int);
int             mappages(pagetable_t, uint64, uint64, uint64, int);
int             mappages_huge(pagetable_t, uint64, uint64, uint64, int);
pagetable_t     uvmcreate(void);
uint64          uvmalloc(pagetable_t, uint64, uint64, int);
uint64          uvmdealloc(pagetable_t, uint64, uint64);
int             uvmcopy(pagetable_t, pagetable_t, uint64);
void            uvmfree(pagetable_t, uint64);
void            uvmunmap(pagetable_t, uint64, uint64, int);
void            uvmclear(pagetable_t, uint64);
pte_t *         walk(pagetable_t, uint64, int);
uint64          walkaddr(pagetable_t, uint64);
int             copyout(pagetable_t, uint64, char *, uint64);
int             copyin(pagetable_t, char *, uint64, uint64);
int             copyinstr(pagetable_t, char *, uint64, uint64);
int             ismapped(pagetable_t, uint64);
uint64          vmfault(pagetable_t, uint64, int);

// cow.c
void            cowinit(void);
void            cow_incref(uint64 pa);
int             cow_decref(uint64 pa);
int             cow_getref(uint64 pa);
int             cow_uvmcopy(pagetable_t old, pagetable_t new, uint64 sz);
int             cow_handle_fault(pagetable_t pagetable, uint64 va);

// futex/clone syscalls
void            futexinit(void);
int             futex_wait(uint64 uaddr, uint expected, uint64 uts);
int             futex_wake(uint64 uaddr, int nwake);

// plic.c
void            plicinit(void);
void            plicinithart(void);
int             plic_claim(void);
void            plic_complete(int);

// virtio_disk.c
void            virtio_disk_init(void);
void            virtio_disk_rw(struct buf *, int);
void            virtio_disk_intr(void);

// number of elements in fixed-size array
#define NELEM(x) (sizeof(x)/sizeof((x)[0]))


//sfr 新加的部分 --vfs+fat32
struct vnode;
struct vops; //史方荣改的：VFS 操作表前向声明
void vfs_init(void); int vfs_namex(char *path, int nameiparent, char *name, struct vnode **out); void vfs_set_root(struct vnode *v); void vref(struct vnode *v); void vput(struct vnode *v); struct vnode *vget(struct vops *ops, void *priv, int type, int dev);
struct vnode *xv6_mount_root(void);
int fat32_mount(int dev, struct vnode **root_out);
uint fat32_root_cluster(void);
void pagecache_init(void); int pagecache_read(struct vnode *vn, int user, uint64 dst, uint off, uint n); int pagecache_write(struct vnode *vn, int user, uint64 src, uint off, uint n); void pagecache_invalidate(struct vnode *vn); int pagecache_reclaim(int target); //史方荣改的：页面缓存接口
void pagecache_stats(uint64 *hits, uint64 *misses, uint64 *evicted);
