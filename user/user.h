#define SBRK_ERROR ((char *)-1)

struct stat;
struct statfs; //史方荣改的
struct meminfo;
struct vmmapinfo;
struct timespec;

// system calls
int fork(void);
int exit(int) __attribute__((noreturn));
int wait(int*);
int pipe(int*);
int write(int, const void*, int);
int read(int, void*, int);
int close(int);
int kill(int);
int exec(const char*, char**);
int open(const char*, int);
int mknod(const char*, short, short);
int unlink(const char*);
int fstat(int fd, struct stat*);
int link(const char*, const char*);
int mkdir(const char*);
int chdir(const char*);
int dup(int);
int getpid(void);
char* sys_sbrk(int,int);
int pause(int);
int uptime(void);
int futex(void *uaddr, int op, int val, const struct timespec *timeout, void *uaddr2, int val3);
// thread/futex syscalls
int clone(void (*fn)(void*), void *arg, void *stack);
int join(int tid, void **retval);
void thread_exit(void* retval) __attribute__((noreturn));

// FAT32/VFS extended syscalls (moved numbers)
int lseek(int fd, int off, int whence);            //史方荣改的
int ftruncate(int fd, int length);                 //史方荣改的
int pread(int fd, void *buf, int n, int off);      //史方荣改的
int pwrite(int fd, const void *buf, int n, int off); //史方荣改的
int fsync(int fd);                                 //史方荣改的
int statfs(int fd, struct statfs *st);             //史方荣改的
int meminfo(struct meminfo *mi);
uint64 maphuge(int n);
int pcstat(struct meminfo *mi);
int pcreclaim(int n);
int schedctl(int pol);
int vmmapinfo(void *va, struct vmmapinfo *out);
int netping(uint32 ip);
int udpsend(uint32 ip, uint16 dport, uint16 sport, const void *buf, int len);
int udprecv(uint16 port, void *buf, int maxlen, uint32 *src_ip, uint16 *src_port, int timeout_ticks);
int tcpconnect(uint32 ip, uint16 dport, uint16 sport);
int tcpsend(int cid, const void *buf, int len);
int tcprecv(int cid, void *buf, int maxlen, int timeout_ticks);
int tcpclose(int cid);

// 调度策略参数（与内核保持一致）
#define SCHED_MLFQ 0
#define SCHED_FAIR 1

// ulib.c
int stat(const char*, struct stat*);
char* strcpy(char*, const char*);
void *memmove(void*, const void*, int);
char* strchr(const char*, char c);
int strcmp(const char*, const char*);
char* gets(char*, int max);
uint strlen(const char*);
void* memset(void*, int, uint);
int atoi(const char*);
int memcmp(const void *, const void *, uint);
void *memcpy(void *, const void *, uint);
char* sbrk(int);
char* sbrklazy(int);

// printf.c
void fprintf(int, const char*, ...) __attribute__ ((format (printf, 2, 3)));
void printf(const char*, ...) __attribute__ ((format (printf, 1, 2)));

// umalloc.c
void* malloc(uint);
void free(void*);
