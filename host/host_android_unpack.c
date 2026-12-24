// Unpacks the runtime (worker, Python's library) from the APK into the app's folder. See the header.
#include "host_android_logic.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <zlib.h>

enum { MOST_FILES = 20000, LONGEST_NAME = 512 };
#define MOST_BYTES (UINT64_C(512) << 20)

typedef struct Entry { Str name; const u8 *data; u32 packed, size, crc; int method; bool dir; } Entry;
typedef struct Unpack {
    const u8 *zip;
    size_t n;
    const char *dir;
    const atomic_bool *stop;
    char *err;
    size_t err_len;
} Unpack;

static u32 le16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 le32(const u8 *p) { return le16(p) | le16(p + 2) << 16; }

static bool PRINTF_LIKE(2, 3) fail(const Unpack *u, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(u->err, u->err_len, fmt, ap);
    va_end(ap);
    return false;
}

// Relative, inside the folder, printable, and not our own sign of completeness.
static bool name_ok(Str s)
{
    if (!s.n || s.n > LONGEST_NAME || str_eq(s, S(".ready"))) return false;
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] < 32 || s.p[i] == 127 || s.p[i] == '\\' || s.p[i] == ':') return false;
    while (s.n) {
        Str part = str_cut(&s, '/');
        if (!part.n || str_eq(part, S(".")) || str_eq(part, S(".."))) return false;
    }
    return true;
}

// The table at the end. Returns the number of entries and where they start, or -1.
static int directory(const Unpack *u, size_t *start, size_t *end)
{
    if (u->n < 22) return -1;
    size_t last = u->n - 22, first = last > 65535 ? last - 65535 : 0;
    for (size_t at = last + 1; at-- > first;) {
        const u8 *p = u->zip + at;
        if (le32(p) != 0x06054b50 || le16(p + 20) != u->n - at - 22) continue;
        u32 count = le16(p + 10), size = le32(p + 12), offset = le32(p + 16);
        if (le16(p + 4) || le16(p + 6) || le16(p + 8) != count || count > MOST_FILES) return -1;
        if (offset > at || size != at - offset) return -1;  // also refuses ZIP64, whose fields are all ones
        *start = offset, *end = at;
        return (int)count;
    }
    return -1;
}

static bool entry_read(const Unpack *u, size_t *at, size_t end, size_t table, Entry *e)
{
    const u8 *p = u->zip + *at;
    if (end - *at < 46 || le32(p) != 0x02014b50) return fail(u, "damaged table");
    size_t name = le16(p + 28), whole = 46 + name + le16(p + 30) + le16(p + 32);
    if (end - *at < whole) return fail(u, "damaged table");
    *at += whole;
    *e = (Entry){.name = {(const char *)p + 46, name}, .method = (int)le16(p + 10), .crc = le32(p + 16),
                 .packed = le32(p + 20), .size = le32(p + 24)};
    e->dir = name && e->name.p[name - 1] == '/';
    if (e->dir) e->name.n--;
    if (!name_ok(e->name)) return fail(u, "refused name in entry");
    if (le16(p + 8) & 1) return fail(u, "encrypted entry");
    if (e->method != 0 && e->method != 8) return fail(u, "unknown compression");
    u32 kind = p[5] == 3 ? le32(p + 38) >> 28 : 0;  // made on Unix: the type of the file. 4 folder, 8 file
    if (kind && kind != (e->dir ? 4u : 8u)) return fail(u, "not a plain file");
    size_t local = le32(p + 42);
    if (local > table || table - local < 30) return fail(u, "entry outside the file");
    const u8 *l = u->zip + local;
    if (le32(l) != 0x04034b50) return fail(u, "damaged entry");
    size_t body = 30 + le16(l + 26) + le16(l + 28);
    if (table - local < body || table - local - body < e->packed) return fail(u, "entry outside the file");
    e->data = l + body;
    if (e->dir ? e->size != 0 : e->method == 0 && e->packed != e->size) return fail(u, "wrong size");
    return true;
}

static bool write_all(int fd, const u8 *p, size_t n)
{
    while (n) {
        ssize_t k = write(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        p += k, n -= (size_t)k;
    }
    return true;
}

static bool inflate_to(const Unpack *u, const Entry *e, int fd)
{
    u8 out[65536];
    z_stream z = {.next_in = (Bytef *)(uintptr_t)e->data, .avail_in = e->packed};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return fail(u, "out of memory");
    u32 crc = 0;
    u64 total = 0;
    int r = Z_OK;
    bool good = true;
    while (good && r != Z_STREAM_END) {
        z.next_out = out, z.avail_out = sizeof out;
        r = inflate(&z, Z_NO_FLUSH);
        size_t n = sizeof out - z.avail_out;
        total += n;
        if ((r != Z_OK && r != Z_STREAM_END) || (r == Z_OK && !n) || total > e->size) good = fail(u, "damaged data");
        else if (!write_all(fd, out, n)) good = fail(u, "cannot write: %s", strerror(errno));
        else crc = (u32)crc32(crc, out, (uInt)n);
        if (good && atomic_load(u->stop)) good = fail(u, "stopped");
    }
    inflateEnd(&z);
    if (good && (total != e->size || crc != e->crc || z.avail_in)) good = fail(u, "wrong checksum");
    return good;
}

static bool entry_write(const Unpack *u, const Entry *e, char *made, size_t made_cap)
{
    char path[4096];
    int n = snprintf(path, sizeof path, "%s/%.*s", u->dir, (int)e->name.n, e->name.p);
    if (n < 0 || (size_t)n >= sizeof path) return fail(u, "path too long");
    char *slash = strrchr(path, '/');
    if (!e->dir) *slash = 0;
    if (strcmp(path, made) && !dir_make(path)) return fail(u, "cannot make a folder: %s", strerror(errno));
    scopy(made, made_cap, path);
    if (e->dir) return true;
    *slash = '/';
    // EXCL refuses duplicates; there are no links, because nothing here ever makes one.
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return fail(u, "cannot create a file: %s", strerror(errno));
    bool good;
    if (e->method == 8) good = inflate_to(u, e, fd);
    else if ((u32)crc32(0, e->data, e->size) != e->crc) good = fail(u, "wrong checksum");
    else good = write_all(fd, e->data, e->size) || fail(u, "cannot write: %s", strerror(errno));
    if (close(fd) && good) good = fail(u, "cannot write: %s", strerror(errno));
    return good;
}

bool zip_unpack(const u8 *zip, size_t n, const char *dir, const atomic_bool *stop, char *err, size_t err_len)
{
    Unpack u = {zip, n, dir, stop, err, err_len};
    size_t at = 0, end = 0;
    int count = directory(&u, &at, &end);
    if (count < 0) return fail(&u, "not a usable zip");
    size_t table = at;
    char made[4096] = "";
    u64 total = 0;
    for (int i = 0; i < count; i++) {
        Entry e;
        if (atomic_load(stop)) return fail(&u, "stopped");
        if (!entry_read(&u, &at, end, table, &e)) return false;
        if ((total += e.size) > MOST_BYTES) return fail(&u, "too big");
        if (!entry_write(&u, &e, made, sizeof made)) return false;
    }
    return at == end || fail(&u, "damaged table");
}

bool stamp_ok(Str s)
{
    if (!s.n || s.n > 64 || str_ends(s, S(".tmp"))) return false;
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

typedef struct Old { const char *files, *keep; } Old;
static bool drop_old(void *ctx, const char *name, bool is_dir)
{
    const Old *o = ctx;
    if (is_dir && !strncmp(name, "runtime-", 8) && strcmp(name, o->keep)) {
        char path[4096];
        int n = snprintf(path, sizeof path, "%s/%s", o->files, name);
        if (n > 0 && (size_t)n < sizeof path && !dir_remove(path)) LOGW("runtime: could not delete %s", name);
    }
    return true;
}

// Everything must be on the disk before the rename is, or a power cut leaves a complete-looking folder.
static void flush_disk(const char *dir)
{
    int (*sync_one)(int) = NULL;
    *(void **)&sync_one = dlsym(RTLD_DEFAULT, "syncfs");  // Android 9 and later
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0 || !sync_one || sync_one(fd)) sync();
    if (fd >= 0) close(fd);
}

bool runtime_install(const u8 *zip, size_t n, const char *files, const char *stamp, const atomic_bool *stop,
                     char *err, size_t err_len)
{
    char name[80], path[4096], temp[4104], ready[4112];
    if (!stamp_ok(str(stamp)) || strlen(files) > 4000) {
        snprintf(err, err_len, "bad stamp or folder");
        return false;
    }
    snprintf(name, sizeof name, "runtime-%s", stamp);
    snprintf(path, sizeof path, "%s/%s", files, name);
    snprintf(temp, sizeof temp, "%s.tmp", path);
    snprintf(ready, sizeof ready, "%s/.ready", path);
    if (!file_exists(ready)) {
        dir_remove(temp), dir_remove(path);
        if (!dir_make(temp)) {
            snprintf(err, err_len, "cannot make a folder: %s", strerror(errno));
            return false;
        }
        bool good = zip_unpack(zip, n, temp, stop, err, err_len);
        if (good) {
            snprintf(ready, sizeof ready, "%s/.ready", temp);
            good = file_write_atomic(ready, "1\n", 2);
            if (good) flush_disk(temp);
            good = good && file_rename(temp, path);
            if (!good) snprintf(err, err_len, "cannot finish: %s", strerror(errno));
        }
        if (!good) {
            dir_remove(temp);
            return false;
        }
    }
    Old old = {files, name};
    dir_list(files, drop_old, &old);
    return true;
}
