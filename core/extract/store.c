// Version ordering, atomic extractor state, and leases for installations in use.
#include "updater.h"

static bool version_parts(Str s, u32 v[4])
{
    if (s.n < 10 || s.n >= XVERSION)
        return false;
    for (int i = 0; i < 4; ++i) {
        size_t width = i == 0 ? 4 : i == 3 ? 6 : 2;
        if (i == 3 && !s.n)
            break;
        if (s.n < width)
            return false;
        for (size_t j = 0; j < width; ++j) {
            unsigned d = (u8)s.p[j] - (unsigned)'0';
            if (d > 9)
                return false;
            v[i] = v[i] * 10 + d;
        }
        s.p += width;
        s.n -= width;
        if (i == 3 || (i == 2 && !s.n))
            break;
        if (!s.n || *s.p != '.')
            return false;
        ++s.p;
        --s.n;
        if (!s.n)
            return false;
    }
    return !s.n && v[0] >= 2000 && v[1] >= 1 && v[1] <= 12 && v[2] >= 1 && v[2] <= 31;
}

bool xu_version(Str v)
{
    u32 parts[4] = {0};
    return version_parts(v, parts);
}

int xu_compare(const char *a, const char *b)
{
    u32 first[4] = {0}, second[4] = {0};
    bool f = version_parts(str(a), first), s = version_parts(str(b), second);
    if (!f || !s)
        return (int)f - (int)s;
    for (int i = 0; i < 4; ++i)
        if (first[i] != second[i])
            return first[i] > second[i] ? 1 : -1;
    return 0;
}

char *xu_path(Arena *a, const char *root, const char *version)
{
    return arena_fmt(a, "%s/%s/yt-dlp", root, version);
}

bool xu_lease(XLock *lock, const char *root, const char *version, bool shared)
{
    Arena tmp = {0};
    bool ok = xl_take(lock, arena_fmt(&tmp, "%s/.lease-%s", root, version), shared);
    arena_free(&tmp);
    return ok;
}

bool xu_lock(XLock *lock, const char *root)
{
    Arena tmp = {0};
    bool ok = dir_make(root) && xl_take(lock, arena_fmt(&tmp, "%s/.update-lock", root), false);
    arena_free(&tmp);
    return ok;
}

static void field(XVersion out, const J *j, const char *name)
{
    Str value = json_str(j, name);
    if (xu_version(value))
        memcpy(out, value.p, value.n);
}

XStore xu_load(const char *root)
{
    XStore s = {0};
    Arena tmp = {0};
    Buf bytes = {0};
    if (file_read(arena_fmt(&tmp, "%s/state.json", root), 8192, &bytes)) {
        const J *j = json_parse(&tmp, (Str){bytes.p, bytes.n});
        field(s.active, j, "active");
        field(s.previous, j, "previous");
        field(s.highest, j, "highest");
        field(s.rejected, j, "rejected");
        s.checked = json_int(j, "checked_at", 0);
        s.updated = json_int(j, "updated_at", 0);
        s.broken_check = json_int(j, "broken_check_at", 0);
        s.rejected_until = json_int(j, "rejected_until", 0);
    }
    if (xu_compare(s.active, s.highest) > 0)
        scopy(s.highest, sizeof(s.highest), s.active);
    if (xu_compare(s.previous, s.highest) > 0)
        scopy(s.highest, sizeof(s.highest), s.previous);
    buf_free(&bytes);
    arena_free(&tmp);
    return s;
}

bool xu_save(const char *root, const XStore *s)
{
    Arena tmp = {0};
    Buf json = {0};
    buf_fmt(&json, "{\"active\":\"%s\",\"previous\":\"%s\",\"highest\":\"%s\",\"rejected\":\"%s\","
                   "\"checked_at\":%lld,\"updated_at\":%lld,\"broken_check_at\":%lld,\"rejected_until\":%lld}\n",
            s->active, s->previous, s->highest, s->rejected, (long long)s->checked,
            (long long)s->updated, (long long)s->broken_check,
            (long long)s->rejected_until);
    bool ok = file_write_atomic(arena_fmt(&tmp, "%s/state.json", root), json.p, json.n);
    buf_free(&json);
    arena_free(&tmp);
    return ok;
}

typedef struct Prune {
    const char *root, *candidate;
    const XStore *store;
} Prune;

static bool prune_one(void *ctx, const char *name, bool is_dir)
{
    const Prune *p = ctx;
    if (!is_dir || !xu_version(str(name)) || !strcmp(name, p->store->active) ||
        !strcmp(name, p->store->previous) || !strcmp(name, p->candidate))
        return true;
    XLock lease = {0};
    if (xu_lease(&lease, p->root, name, false)) {
        Arena tmp = {0};
        (void)dir_remove(arena_fmt(&tmp, "%s/%s", p->root, name));
        arena_free(&tmp);
        xl_drop(&lease);
    }
    return true;
}

void xu_prune(const char *root, const XStore *s, const char *candidate)
{
    Prune p = {root, candidate, s};
    (void)dir_list(root, prune_one, &p);
}
