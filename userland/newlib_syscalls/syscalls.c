#include "../user_syscall.h"

/* GOROS Newlib Syscall Portu (x86_64 int 0x80 koprusu)
 *
 * Newlib (libgloss) ile derlenen uygulamalar bu fonksiyonlari kullanarak
 * GOROS cekirdegine baglanir: _exit, _sbrk, _write, _read, _open, _close,
 * _lseek, _fstat, _isatty, _getpid, _kill, _gettimeofday, _unlink.
 */

struct goros_stat
{
    uint32_t st_dev;
    uint32_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_size;
};

struct goros_timeval
{
    int64_t tv_sec;
    int64_t tv_usec;
};

int goros_errno = 0;

void _exit(int status)
{
    sys_exit(status);
}

void* _sbrk(int64_t incr)
{
    void* prev = sys_sbrk(incr);
    if (prev == (void*)-1)
    {
        goros_errno = 12; /* ENOMEM */
        return (void*)-1;
    }
    return prev;
}

int64_t _write(int fd, const void* buf, size_t count)
{
    int64_t r = sys_write(fd, buf, (uint64_t)count);
    if (r < 0)
    {
        goros_errno = 5; /* EIO */
        return -1;
    }
    return r;
}

int64_t _read(int fd, void* buf, size_t count)
{
    int64_t r;
    if (fd == 0)
        r = sys_read(buf, (uint64_t)count);
    else
        r = sys_fread(fd, buf, (uint64_t)count);

    if (r < 0)
    {
        goros_errno = 5; /* EIO */
        return -1;
    }
    return r;
}

int _open(const char* name, int flags, int mode)
{
    (void)flags;
    (void)mode;
    int64_t fd = sys_open(name);
    if (fd < 0)
    {
        goros_errno = 2; /* ENOENT */
        return -1;
    }
    return (int)fd;
}

int _close(int fd)
{
    return (sys_close(fd) == 0) ? 0 : -1;
}

int64_t _lseek(int fd, int64_t offset, int whence)
{
    int64_t r = sys_lseek(fd, offset, whence);
    if (r < 0)
    {
        goros_errno = 22; /* EINVAL */
        return -1;
    }
    return r;
}

int _fstat(int fd, struct goros_stat* st)
{
    if (st == NULL)
        return -1;
    st->st_dev = 0;
    st->st_ino = (uint32_t)fd;
    st->st_mode = (fd <= 2) ? 0020000U : 0100000U; /* S_IFCHR / S_IFREG */
    st->st_nlink = 1;
    st->st_uid = 0;
    st->st_gid = 0;
    st->st_size = 0;
    return 0;
}

int _isatty(int fd)
{
    return (fd >= 0 && fd <= 2) ? 1 : 0;
}

int _getpid(void)
{
    return (int)sys_getpid();
}

int _kill(int pid, int sig)
{
    (void)pid;
    (void)sig;
    goros_errno = 22; /* EINVAL */
    return -1;
}

int _gettimeofday(struct goros_timeval* tv, void* tz)
{
    (void)tz;
    if (tv != NULL)
    {
        uint64_t ms = sys_uptime();
        tv->tv_sec = (int64_t)(ms / 1000ULL);
        tv->tv_usec = (int64_t)((ms % 1000ULL) * 1000ULL);
    }
    return 0;
}

int _unlink(const char* name)
{
    (void)name;
    goros_errno = 30; /* EROFS / desteklenmiyor */
    return -1;
}
