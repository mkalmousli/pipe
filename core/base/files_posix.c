// POSIX file I/O and directory traversal with descriptor-relative removal.
#ifndef _WIN32
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#include "base.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static bool missing(int error)
{
    return error == ENOENT || error == ENOTDIR;
}

bool file_read(const char *path, size_t max, Buf *out)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (u64)st.st_size <= max;
    Buf data = {0};
    char chunk[16384];
    while (ok) {
        size_t left = max - data.n;
        size_t want = left < sizeof(chunk) ? left + 1 : sizeof(chunk);
        ssize_t got = read(fd, chunk, want);
        if (got < 0 && errno == EINTR)
            continue;
        if (got == 0)
            break;
        if (got < 0 || (size_t)got > left || (size_t)got >= SIZE_MAX - data.n) {
            ok = false;
            break;
        }
        buf_add(&data, chunk, (size_t)got);
    }
    if (close(fd) != 0)
        ok = false;
    if (ok) {
        if (!data.p)
            buf_add(&data, NULL, 0);
        buf_free(out);
        *out = data;
    } else {
        buf_free(&data);
    }
    return ok;
}

static int create_temp(Buf *temp)
{
    static const char hex[] = "0123456789abcdef";
    buf_str(temp, ".pipe-000000000000000000000000");
    char *suffix = temp->p + temp->n - 24;
    for (int attempt = 0; attempt < 16; ++attempt) {
        u8 bytes[12];
        if (!random_bytes(bytes, sizeof(bytes)))
            break;
        for (size_t i = 0; i < sizeof(bytes); ++i) {
            suffix[2 * i] = hex[bytes[i] >> 4];
            suffix[2 * i + 1] = hex[bytes[i] & 15];
        }
        int fd = open(temp->p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0)
            return fd;
        if (errno != EEXIST && errno != EINTR)
            break;
    }
    return -1;
}

bool file_write_atomic(const char *path, const void *p, size_t n)
{
    if (!*path || path[strlen(path) - 1] == '/')
        return false;
    const char *slash = strrchr(path, '/');
    Buf temp = {0};
    if (slash)
        buf_add(&temp, path, (size_t)(slash - path) + 1);
    int fd = create_temp(&temp);
    bool ok = fd >= 0;
    const char *bytes = p;
    if (ok) {
        while (n) {
            ssize_t sent = write(fd, bytes, MIN(n, (size_t)1024 * 1024));
            if (sent < 0 && errno == EINTR)
                continue;
            if (sent <= 0) {
                ok = false;
                break;
            }
            bytes += (size_t)sent;
            n -= (size_t)sent;
        }
        if (ok) {
            int result;
            do {
                result = fsync(fd);
            } while (result < 0 && errno == EINTR);
            ok = result == 0;
        }
        if (close(fd) != 0)
            ok = false;
        if (ok)
            ok = file_rename(temp.p, path);
        if (!ok)
            unlink(temp.p);
    }
    buf_free(&temp);
    return ok;
}

bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

i64 file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (i64)st.st_size : -1;
}

bool file_remove(const char *path)
{
    return unlink(path) == 0 || missing(errno);
}

bool file_rename(const char *from, const char *to)
{
    return rename(from, to) == 0;
}

static bool make_one(const char *path)
{
    if (mkdir(path, 0700) == 0)
        return true;
    if (errno != EEXIST)
        return false;
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool dir_make(const char *path)
{
    if (!*path)
        return false;
    char *copy = xstrdup(path);
    bool ok = true;
    for (char *p = copy + 1; *p; ++p) {
        if (*p != '/' || p[-1] == '/')
            continue;
        *p = '\0';
        ok = make_one(copy);
        *p = '/';
        if (!ok)
            break;
    }
    if (ok)
        ok = make_one(copy);
    free(copy);
    return ok;
}

static bool dot_entry(const char *name)
{
    return name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]));
}

bool dir_list(const char *path, bool (*fn)(void *, const char *, bool), void *ctx)
{
    DIR *dir = opendir(path);
    if (!dir)
        return false;
    bool ok = true;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            ok = errno == 0;
            break;
        }
        if (dot_entry(entry->d_name))
            continue;
        bool is_dir = entry->d_type == DT_DIR;
        if (entry->d_type == DT_UNKNOWN) {
            struct stat st;
            if (fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                if (errno == ENOENT)
                    continue;
                ok = false;
                break;
            }
            is_dir = S_ISDIR(st.st_mode);
        }
        if (!fn(ctx, entry->d_name, is_dir))
            break;
    }
    return closedir(dir) == 0 && ok;
}

static int open_dir(int parent, const char *name)
{
    return openat(parent, name, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
}

typedef struct Removal {
    struct Removal *parent;
    DIR *dir;
    // The parent stream does not advance until this child closes.
    const char *name;
} Removal;

static bool remove_tree(int parent_fd, const char *name)
{
    struct stat st;
    if (fstatat(parent_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT;
    if (S_ISLNK(st.st_mode))
        return unlinkat(parent_fd, name, 0) == 0 || errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return false;

    Removal *top = NULL;
    bool ok = true;
    do {
        int enclosing = top ? dirfd(top->dir) : parent_fd;
        int fd = open_dir(enclosing, name);
        if (fd >= 0) {
            DIR *dir = fdopendir(fd);
            if (dir) {
                Removal *child = NEW(Removal);
                *child = (Removal){top, dir, name};
                top = child;
            } else {
                close(fd);
                ok = false;
            }
        } else if (errno != ENOENT) {
            ok = false;
        }

        bool descend = false;
        while (top && ok && !descend) {
            errno = 0;
            struct dirent *entry = readdir(top->dir);
            if (!entry) {
                ok = errno == 0;
                Removal *done = top;
                top = done->parent;
                int parent = top ? dirfd(top->dir) : parent_fd;
                if (closedir(done->dir) != 0)
                    ok = false;
                if (ok && unlinkat(parent, done->name, AT_REMOVEDIR) != 0 && errno != ENOENT)
                    ok = false;
                free(done);
                continue;
            }
            name = entry->d_name;
            if (dot_entry(name))
                continue;
            int fd_here = dirfd(top->dir);
            if (unlinkat(fd_here, name, 0) == 0 || errno == ENOENT)
                continue;
            if (fstatat(fd_here, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                ok = errno == ENOENT;
            } else if (S_ISDIR(st.st_mode)) {
                descend = true;
            } else {
                ok = false;
            }
        }
        if (!descend)
            break;
    } while (ok);

    while (top) {
        Removal *done = top;
        top = done->parent;
        closedir(done->dir);
        free(done);
    }
    return ok;
}

bool dir_remove(const char *path)
{
    size_t n = strlen(path);
    if (n < 8)
        return false;
    char *copy = xstrdup(path);
    size_t out = 0, depth = 0;
    char *last = NULL;
    for (char *p = copy; *p;) {
        while (*p == '/')
            ++p;
        if (!*p)
            break;
        char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            free(copy);
            return false;
        }
        if (len != 1 || p[0] != '.') {
            if (out || path[0] == '/')
                copy[out++] = '/';
            last = copy + out;
            memmove(last, p, len);
            out += len;
            ++depth;
        }
        p += len;
    }
    copy[out] = '\0';
    if (out < 8 || !depth) {
        free(copy);
        return false;
    }

    bool ok = false;
    int parent = open_dir(AT_FDCWD, path[0] == '/' ? "/" : ".");
    if (parent >= 0) {
        char *part = copy + (path[0] == '/');
        while (part != last) {
            char *slash = strchr(part, '/');
            *slash = '\0';
            int fd = open_dir(parent, part);
            int error = errno;
            close(parent);
            parent = fd;
            if (fd < 0) {
                ok = error == ENOENT;
                break;
            }
            part = slash + 1;
        }
        if (parent >= 0) {
            ok = remove_tree(parent, last);
            close(parent);
        }
    }
    free(copy);
    return ok;
}
#endif
