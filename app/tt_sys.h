/*
 * tt_sys.h - minimal Linux syscall layer for the TomTom ONE (kernel 2.6.13, OABI)
 *
 * The TomTom 2.6.13 kernel only understands the *old* ARM ABI system call
 * convention: the syscall number is encoded in the SWI instruction itself
 * (swi 0x900000 + NR), arguments in r0..r5, result in r0 (negative errno).
 * A modern EABI toolchain emits "svc 0" with the number in r7, which this
 * kernel cannot decode, so every syscall goes through the macros below.
 *
 * Note on ioctl numbers: the kernel was built with an OABI gcc 3.3, where
 * every struct is padded to a multiple of 4 bytes. ioctl codes that embed
 * sizeof(struct) are therefore hard-coded here with the kernel's sizes.
 */
#ifndef TT_SYS_H
#define TT_SYS_H

#include <stdint.h>
#include <stddef.h>

#define TT_NR(n) (0x900000 + (n))

/* OABI syscall numbers (asm-arm/unistd.h, 2.6.13) */
#define NR_exit            1
#define NR_fork            2
#define NR_read            3
#define NR_write           4
#define NR_open            5
#define NR_close           6
#define NR_unlink         10
#define NR_execve         11
#define NR_lseek          19
#define NR_getpid         20
#define NR_sync           36
#define NR_kill           37
#define NR_rename         38
#define NR_mkdir          39
#define NR_pipe           42
#define NR_signal         48
#define NR_brk            45
#define NR_ioctl          54
#define NR_umount2        52
#define NR_gettimeofday   78
#define NR_settimeofday   79
#define NR_reboot         88
#define NR_munmap         91
#define NR_setpriority    97
#define NR_statfs         99
#define NR_stat          106
#define NR_fstat         108
#define NR_wait4         114
#define NR_uname         122
#define NR_getdents      141
#define NR_nanosleep     162
#define NR_mmap2         192
#define NR_exit_group    248
#define NR_clock_gettime 263

#define TT_SC_ASM(nr, ...) \
    __asm__ volatile("swi %c1" : "+r"(_r0) : "i"(TT_NR(nr)), ##__VA_ARGS__ : "memory", "lr")

#define TT_SYSCALL0(nr) ({ register long _r0 __asm__("r0") = 0; TT_SC_ASM(nr); _r0; })
#define TT_SYSCALL1(nr, a) ({ register long _r0 __asm__("r0") = (long)(a); TT_SC_ASM(nr); _r0; })
#define TT_SYSCALL2(nr, a, b) ({ register long _r0 __asm__("r0") = (long)(a); \
    register long _r1 __asm__("r1") = (long)(b); TT_SC_ASM(nr, "r"(_r1)); _r0; })
#define TT_SYSCALL3(nr, a, b, c) ({ register long _r0 __asm__("r0") = (long)(a); \
    register long _r1 __asm__("r1") = (long)(b); register long _r2 __asm__("r2") = (long)(c); \
    TT_SC_ASM(nr, "r"(_r1), "r"(_r2)); _r0; })
#define TT_SYSCALL4(nr, a, b, c, d) ({ register long _r0 __asm__("r0") = (long)(a); \
    register long _r1 __asm__("r1") = (long)(b); register long _r2 __asm__("r2") = (long)(c); \
    register long _r3 __asm__("r3") = (long)(d); TT_SC_ASM(nr, "r"(_r1), "r"(_r2), "r"(_r3)); _r0; })
#define TT_SYSCALL6(nr, a, b, c, d, e, f) ({ register long _r0 __asm__("r0") = (long)(a); \
    register long _r1 __asm__("r1") = (long)(b); register long _r2 __asm__("r2") = (long)(c); \
    register long _r3 __asm__("r3") = (long)(d); register long _r4 __asm__("r4") = (long)(e); \
    register long _r5 __asm__("r5") = (long)(f); \
    TT_SC_ASM(nr, "r"(_r1), "r"(_r2), "r"(_r3), "r"(_r4), "r"(_r5)); _r0; })

/* Linux/ARM open() flags (NOT newlib's values) */
#define TT_O_RDONLY    00
#define TT_O_WRONLY    01
#define TT_O_RDWR      02
#define TT_O_CREAT     0100
#define TT_O_EXCL      0200
#define TT_O_NOCTTY    0400
#define TT_O_TRUNC     01000
#define TT_O_APPEND    02000
#define TT_O_NONBLOCK  04000
#define TT_O_DIRECTORY 040000

#define TT_PROT_READ   1
#define TT_PROT_WRITE  2
#define TT_MAP_SHARED  1
#define TT_MAP_ANON    0x20
#define TT_MAP_FAILED  ((void *)-1)

#define TT_CLOCK_MONOTONIC 1
#define TT_SIGKILL 9
#define TT_SIGPIPE 13
#define TT_SIG_IGN 1
#define TT_WNOHANG 1

struct tt_timespec { long tv_sec; long tv_nsec; };
struct tt_timeval  { long tv_sec; long tv_usec; };

/* struct stat as seen by the 2.6 ARM kernel (old stat, NR 106/108) */
struct tt_kstat {
    unsigned long  st_dev, st_ino;
    unsigned short st_mode, st_nlink, st_uid, st_gid;
    unsigned long  st_rdev, st_size, st_blksize, st_blocks;
    unsigned long  st_atime_, st_atime_nsec, st_mtime_, st_mtime_nsec, st_ctime_, st_ctime_nsec;
    unsigned long  __unused4, __unused5;
};

struct tt_statfs {   /* struct statfs, 32-bit */
    long f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree;
    int  f_fsid[2];
    long f_namelen, f_frsize, f_spare[5];
};

struct tt_dirent {   /* struct linux_dirent (getdents) */
    unsigned long  d_ino;
    unsigned long  d_off;
    unsigned short d_reclen;
    char           d_name[1];
};

static inline int  tt_open(const char *p, int fl)              { return TT_SYSCALL3(NR_open, p, fl, 0644); }
static inline int  tt_close(int fd)                            { return TT_SYSCALL1(NR_close, fd); }
static inline long tt_read(int fd, void *b, size_t n)          { return TT_SYSCALL3(NR_read, fd, b, n); }
static inline long tt_write(int fd, const void *b, size_t n)   { return TT_SYSCALL3(NR_write, fd, b, n); }
static inline long tt_lseek(int fd, long off, int wh)          { return TT_SYSCALL3(NR_lseek, fd, off, wh); }
static inline int  tt_ioctl(int fd, unsigned long req, long a) { return TT_SYSCALL3(NR_ioctl, fd, req, a); }
static inline int  tt_fork(void)                               { return TT_SYSCALL0(NR_fork); }
static inline int  tt_pipe(int fd[2])                         { return TT_SYSCALL1(NR_pipe, fd); }
static inline long tt_signal(int sig, long handler)            { return TT_SYSCALL2(NR_signal, sig, handler); }
static inline int  tt_kill(int pid, int sig)                   { return TT_SYSCALL2(NR_kill, pid, sig); }
static inline int  tt_getpid(void)                             { return TT_SYSCALL0(NR_getpid); }
static inline int  tt_wait4(int pid, int *st, int opt)         { return TT_SYSCALL4(NR_wait4, pid, st, opt, 0); }
static inline long tt_brk(void *p)                             { return TT_SYSCALL1(NR_brk, p); }
static inline int  tt_execve(const char *f, char *const *a, char *const *e) { return TT_SYSCALL3(NR_execve, f, a, e); }
static inline void tt_sync(void)                               { TT_SYSCALL0(NR_sync); }
static inline int  tt_umount2(const char *p, int fl)           { return TT_SYSCALL2(NR_umount2, p, fl); }
static inline int  tt_reboot(unsigned cmd)                     { return TT_SYSCALL4(NR_reboot, 0xfee1dead, 672274793, cmd, 0); }
static inline int  tt_setpriority(int which, int who, int prio){ return TT_SYSCALL3(NR_setpriority, which, who, prio); }
static inline int  tt_statfs(const char *p, struct tt_statfs *s){ return TT_SYSCALL2(NR_statfs, p, s); }
static inline int  tt_stat(const char *p, struct tt_kstat *s)  { return TT_SYSCALL2(NR_stat, p, s); }
static inline int  tt_fstat(int fd, struct tt_kstat *s)        { return TT_SYSCALL2(NR_fstat, fd, s); }
static inline int  tt_getdents(int fd, void *b, unsigned n)    { return TT_SYSCALL3(NR_getdents, fd, b, n); }
static inline int  tt_rename(const char *a, const char *b)     { return TT_SYSCALL2(NR_rename, a, b); }
static inline int  tt_mkdir(const char *p, int mode)           { return TT_SYSCALL2(NR_mkdir, p, mode); }
static inline int  tt_unlink(const char *p)                    { return TT_SYSCALL1(NR_unlink, p); }
static inline void *tt_mmap(void *addr, size_t len, int prot, int flags, int fd, long off)
{
    long r = TT_SYSCALL6(NR_mmap2, addr, len, prot, flags, fd, off >> 12);
    return (r < 0 && r > -4096) ? TT_MAP_FAILED : (void *)r;
}
static inline int  tt_nanosleep(const struct tt_timespec *t)   { return TT_SYSCALL2(NR_nanosleep, t, 0); }
static inline int  tt_clock_gettime(int clk, struct tt_timespec *t) { return TT_SYSCALL2(NR_clock_gettime, clk, t); }
static inline int  tt_gettimeofday(struct tt_timeval *tv)      { return TT_SYSCALL2(NR_gettimeofday, tv, 0); }
static inline int  tt_settimeofday(const struct tt_timeval *tv){ return TT_SYSCALL2(NR_settimeofday, tv, 0); }
static inline __attribute__((noreturn)) void tt_exit(int code)
{
    TT_SYSCALL1(NR_exit_group, code);
    TT_SYSCALL1(NR_exit, code);
    for(;;);
}

#define TT_REBOOT_RESTART  0x01234567
#define TT_REBOOT_POWEROFF 0x4321FEDC

/* helpers (tt_util.c) */
void     tt_puts(const char *s);
void     tt_putnum(long v);
void     tt_sleep_ms(uint32_t ms);
uint32_t tt_ms(void);
int      tt_read_file(const char *path, char *buf, int max);   /* NUL-terminated, trailing \n stripped */
int      tt_file_exists(const char *path);
int      tt_system(const char *cmd);                            /* fork + /bin/sh -c, async */

#endif
