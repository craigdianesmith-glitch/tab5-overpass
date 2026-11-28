// Minimal newlib hooks over Linux rv32 syscalls, for instruction counting under qemu-user.
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <reent.h>
static long sc(long n, long a, long b, long c) {
    register long a0 asm("a0") = a, a1 asm("a1") = b, a2 asm("a2") = c, a7 asm("a7") = n;
    asm volatile("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a7) : "memory");
    return a0;
}
struct _reent *__getreent(void) { return _impure_ptr; }
int _write(int fd, const void *p, size_t n) { return (int)sc(64, fd, (long)p, (long)n); }
int _read(int fd, void *p, size_t n) { return (int)sc(63, fd, (long)p, (long)n); }
void _exit(int c) { sc(93, c, 0, 0); for (;;) {} }
int _open(const char *path, int flags, int mode) { return (int)sc(56, -100, (long)path, flags); }  // openat
int _close(int fd) { return (int)sc(57, fd, 0, 0); }
int _fstat(int fd, struct stat *st) { st->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { return 1; }
int _lseek(int fd, int o, int w) { return 0; }
int _kill(int p, int s) { return -1; }
int _getpid(void) { return 1; }
int _gettimeofday(struct timeval *tv, void *tz) { if (tv) { tv->tv_sec = 0; tv->tv_usec = 0; } return 0; }
static char *brk_cur;
void *_sbrk(ptrdiff_t inc) {
    if (!brk_cur) brk_cur = (char *)sc(214, 0, 0, 0);
    char *old = brk_cur, *want = brk_cur + inc;
    if ((char *)sc(214, (long)want, 0, 0) != want) { errno = ENOMEM; return (void *)-1; }
    brk_cur = want;
    return old;
}
