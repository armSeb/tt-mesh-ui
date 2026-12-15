/* tt_util.c - small helpers + newlib system-call stubs on top of the OABI layer */
#include "tt_sys.h"
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>

void tt_puts(const char *s) { tt_write(2, s, strlen(s)); }   /* logs on stderr */

void tt_putnum(long v)
{
    char b[16]; int i = 15; int neg = v < 0;
    unsigned long u = neg ? -v : v;
    b[i] = 0;
    do { b[--i] = '0' + u % 10; u /= 10; } while(u && i > 1);
    if(neg) b[--i] = '-';
    tt_puts(&b[i]);
}

void tt_sleep_ms(uint32_t ms)
{
    struct tt_timespec t = { ms / 1000, (ms % 1000) * 1000000L };
    tt_nanosleep(&t);
}

static int use_monotonic = 1;
uint32_t tt_ms(void)
{
    if(use_monotonic) {
        struct tt_timespec ts;
        if(tt_clock_gettime(TT_CLOCK_MONOTONIC, &ts) == 0)
            return (uint32_t)(ts.tv_sec * 1000UL + ts.tv_nsec / 1000000UL);
        use_monotonic = 0;
    }
    struct tt_timeval tv;
    tt_gettimeofday(&tv);
    return (uint32_t)(tv.tv_sec * 1000UL + tv.tv_usec / 1000UL);
}

int tt_read_file(const char *path, char *buf, int max)
{
    int fd = tt_open(path, TT_O_RDONLY);
    if(fd < 0) { buf[0] = 0; return -1; }
    int n = 0;
    while(n < max - 1) {
        long r = tt_read(fd, buf + n, max - 1 - n);
        if(r <= 0) break;
        n += r;
    }
    tt_close(fd);
    buf[n] = 0;
    while(n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) buf[--n] = 0;
    return n;
}

int tt_file_exists(const char *path)
{
    struct tt_kstat st;
    return tt_stat(path, &st) == 0;
}

int tt_system(const char *cmd)
{
    int pid = tt_fork();
    if(pid == 0) {
        char *argv[] = { "sh", "-c", (char *)cmd, 0 };
        char *envp[] = { "PATH=/bin:/sbin:/usr/bin:/usr/sbin", "HOME=/", 0 };
        tt_execve("/bin/sh", argv, envp);
        tt_exit(127);
    }
    return pid;
}

/* ------------------------------------------------------------------ */
/* newlib stubs: needed by libxmp (malloc, stdio) in the audio process */

static char *heap_end;

void *_sbrk(ptrdiff_t incr)
{
    if(!heap_end) heap_end = (char *)tt_brk(0);
    char *prev = heap_end;
    char *want = heap_end + incr;
    char *got = (char *)tt_brk(want);
    if(got < want) { errno = ENOMEM; return (void *)-1; }
    heap_end = want;
    return prev;
}

static int ret_errno(long r) { if(r < 0 && r > -4096) { errno = -r; return -1; } return r; }

int _open(const char *path, int flags, int mode)
{
    int f = flags & 3;
    if(flags & O_CREAT)  f |= TT_O_CREAT;
    if(flags & O_TRUNC)  f |= TT_O_TRUNC;
    if(flags & O_APPEND) f |= TT_O_APPEND;
    if(flags & O_EXCL)   f |= TT_O_EXCL;
    return ret_errno(TT_SYSCALL3(NR_open, path, f, mode));
}
int  _close(int fd)                      { return ret_errno(tt_close(fd)); }
int  _read(int fd, void *b, size_t n)    { return ret_errno(tt_read(fd, b, n)); }
int  _write(int fd, const void *b, size_t n) { return ret_errno(tt_write(fd, b, n)); }
long _lseek(int fd, long off, int wh)    { return ret_errno(tt_lseek(fd, off, wh)); }
int  _isatty(int fd)                     { return fd >= 0 && fd < 3; }
int  _getpid(void)                       { return tt_getpid(); }
int  _kill(int pid, int sig)             { return ret_errno(tt_kill(pid, sig)); }
void _exit(int code)                     { tt_exit(code); }
int  _unlink(const char *p)              { return ret_errno(tt_unlink(p)); }
int  _link(const char *a, const char *b) { (void)a; (void)b; errno = ENOSYS; return -1; }

static void conv_stat(const struct tt_kstat *k, struct stat *s)
{
    memset(s, 0, sizeof(*s));
    s->st_mode = k->st_mode;
    s->st_size = k->st_size;
    s->st_blksize = k->st_blksize;
    s->st_blocks = k->st_blocks;
}
int _fstat(int fd, struct stat *s)
{
    struct tt_kstat k; int r = ret_errno(tt_fstat(fd, &k));
    if(r == 0) conv_stat(&k, s);
    return r;
}
int _stat(const char *p, struct stat *s)
{
    struct tt_kstat k; int r = ret_errno(tt_stat(p, &k));
    if(r == 0) conv_stat(&k, s);
    return r;
}
int _gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    struct tt_timeval k;
    tt_gettimeofday(&k);
    if(tv) { tv->tv_sec = k.tv_sec; tv->tv_usec = k.tv_usec; }
    return 0;
}
