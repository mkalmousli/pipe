// Modules and held files on Linux, Android and macOS.
#ifndef _WIN32
#include "host_private.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void *module_open(const char *path, char *err, size_t err_len) {
    // NOW: symbols are bound here on the side thread, not in the middle of a frame.
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        const char *why = dlerror();
        scopy(err, err_len, why ? why : "dlopen failed");
    }
    return lib;
}

void *module_symbol(void *lib, const char *name) { return dlsym(lib, name); }
void module_close(void *lib) { dlclose(lib); }

i64 uptime_s(void) {
#ifdef CLOCK_BOOTTIME
    const clockid_t clock = CLOCK_BOOTTIME;
#else
    const clockid_t clock = CLOCK_MONOTONIC;   // macOS: counts sleep too
#endif
    struct timespec t;
    return clock_gettime(clock, &t) ? 0 : (i64)t.tv_sec;
}

HeldResult held_open(HeldFile *f, const char *path) {
    f->on = false;
    for (int tries = 0; tries < 8; tries++) {
        int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) return HELD_FAILED;
        int r;
        do r = flock(fd, LOCK_EX | LOCK_NB);
        while (r && errno == EINTR);
        if (r) {
            bool busy = errno == EWOULDBLOCK;
            close(fd);
            return busy ? HELD_BUSY : HELD_FAILED;
        }
        // The previous holder may have removed the file between our open and our lock.
        struct stat mine, there;
        if (!fstat(fd, &mine) && !stat(path, &there) && mine.st_ino == there.st_ino && mine.st_dev == there.st_dev) {
            f->h = fd;
            f->on = true;
            return HELD_OK;
        }
        close(fd);
    }
    return HELD_FAILED;
}

size_t held_read(HeldFile *f, char *out, size_t cap) {
    ssize_t n = pread((int)f->h, out, cap, 0);
    return n > 0 ? (size_t)n : 0;
}

static bool sync_folder_of(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) return true;
    Arena a = {0};
    int fd = open(str_c(&a, (Str){path, (size_t)(slash - path)}), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    arena_free(&a);
    if (fd < 0) return false;
    bool ok = !fsync(fd);
    close(fd);
    return ok;
}

bool held_write(HeldFile *f, const char *path, const char *p, size_t n, bool durable) {
    int fd = (int)f->h;
    if (ftruncate(fd, 0) || pwrite(fd, p, n, 0) != (ssize_t)n) return false;
    // The name has to survive a power loss as well as the contents.
    return !durable || (!fsync(fd) && sync_folder_of(path));
}

void held_close(HeldFile *f, const char *path, bool remove) {
    if (!f->on) return;
    if (remove) unlink(path);   // before the lock goes, so nobody finds a mark that means nothing
    close((int)f->h);
    f->on = false;
}
#else
typedef int host_module_posix_is_empty_here;
#endif
