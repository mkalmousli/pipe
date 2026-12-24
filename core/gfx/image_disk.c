#include "image_io.h"
#include <stdlib.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <sys/utime.h>
#include <windows.h>
typedef struct _stat64 DiskStat;
typedef HANDLE DiskLock;
#define DISK_INVALID INVALID_HANDLE_VALUE

static wchar_t *wide_path(const char *path)
{
    int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,NULL,0);
    if (!n) return NULL;
    wchar_t *wide = NEW_N(wchar_t,n);
    if (MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,n)) return wide;
    free(wide);
    return NULL;
}

static int disk_stat(const char *path, DiskStat *out)
{
    wchar_t *wide = wide_path(path);
    int status = wide ? _wstat64(wide,out) : -1;
    free(wide);
    return status;
}

static void touch(const char *path)
{
    wchar_t *wide = wide_path(path);
    if (wide) _wutime64(wide,NULL);
    free(wide);
}

static DiskLock lock_cache(const char *path)
{
    wchar_t *wide = wide_path(path);
    DiskLock lock = wide ? CreateFileW(wide,GENERIC_WRITE,0,NULL,OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL,NULL) : DISK_INVALID;
    free(wide);
    return lock;
}

static void unlock_cache(DiskLock lock) { CloseHandle(lock); }
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <utime.h>
typedef struct stat DiskStat;
typedef int DiskLock;
#define DISK_INVALID (-1)
#define disk_stat stat

static void touch(const char *path) { utime(path,NULL); }

static DiskLock lock_cache(const char *path)
{
    int fd = open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if (fd < 0 || !flock(fd,LOCK_EX|LOCK_NB)) return fd;
    close(fd);
    return DISK_INVALID;
}

static void unlock_cache(DiskLock lock) { close(lock); }
#endif

enum { DISK_MAX = 200*1024*1024 };
typedef struct DiskEntry {
    char key[33];
    i64 time, bytes;
    long subseconds;
} DiskEntry;
typedef struct DiskScan {
    DiskEntry *entries;
    size_t count, cap;
    i64 bytes;
    const char *dir;
} DiskScan;

static bool scan(void *ctx, const char *name, bool directory)
{
    DiskScan *s = ctx;
    if (directory || strlen(name) != 32 || strspn(name,"0123456789abcdef") != 32) return true;
    Arena a = {0};
    char *path = arena_fmt(&a,"%s/%s",s->dir,name);
    DiskStat st;
    bool ok = disk_stat(path,&st) == 0 && (st.st_mode & S_IFMT) == S_IFREG && st.st_size >= 0;
    arena_free(&a);
    if (!ok) return true;
    if (s->count == s->cap) {
        s->cap = s->cap ? s->cap*2 : 128;
        s->entries = xrealloc(s->entries,mul_size(s->cap,sizeof *s->entries));
    }
    DiskEntry *e = &s->entries[s->count++];
    memcpy(e->key,name,sizeof e->key);
    e->time = st.st_mtime;
#if defined(__APPLE__)
    e->subseconds = st.st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    e->subseconds = 0;
#else
    e->subseconds = st.st_mtim.tv_nsec;
#endif
    e->bytes = st.st_size;
    s->bytes += MIN(e->bytes,(i64)DISK_MAX+1);
    return true;
}

static int order(const void *av, const void *bv)
{
    const DiskEntry *a = av, *b = bv;
    if (a->time != b->time) return a->time < b->time ? -1 : 1;
    if (a->subseconds != b->subseconds) return a->subseconds < b->subseconds ? -1 : 1;
    return strcmp(a->key,b->key);
}

bool gfx_disk_trim(const char *dir, size_t incoming)
{
    if (!dir || incoming > DISK_MAX) return false;
    DiskScan s = {.dir=dir};
    bool listed = dir_list(dir,scan,&s);
    i64 target = DISK_MAX-(i64)incoming;
    if (s.bytes > target) {
        qsort(s.entries,s.count,sizeof *s.entries,order);
        for (size_t i = 0; i < s.count && s.bytes > target; i++) {
            Arena a = {0};
            char *path = arena_fmt(&a,"%s/%s",dir,s.entries[i].key);
            if (file_remove(path)) s.bytes -= MIN(s.entries[i].bytes,(i64)DISK_MAX+1);
            arena_free(&a);
        }
    }
    free(s.entries);
    return listed && s.bytes <= target;
}

void gfx_disk_read(const char *dir, const char *key, Buf *body)
{
    if (!dir) return;
    Arena a = {0};
    char *path = arena_fmt(&a,"%s/%s",dir,key);
    if (file_read(path,IMAGE_BODY_MAX,body)) touch(path);
    arena_free(&a);
}

void gfx_disk_write(const char *dir, const char *key, const Buf *body)
{
    if (!dir || !dir_make(dir)) return;
    Arena a = {0};
    // A replacement core can share the same disk cache during a live swap.
    DiskLock lock = lock_cache(arena_fmt(&a,"%s/.write-lock",dir));
    if (lock != DISK_INVALID) {
        char *path = arena_fmt(&a,"%s/%s",dir,key);
        if (gfx_disk_trim(dir,body->n)) file_write_atomic(path,body->p,body->n);
        unlock_cache(lock);
    }
    arena_free(&a);
}
