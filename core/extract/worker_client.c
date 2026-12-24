// Locates and starts the embedded worker and pumps bounded JSON lines.
#include "worker_client.h"
#include <mbedtls/sha256.h>
#include <stdlib.h>

extern const u8 asset_worker_py[];
extern const u32 asset_worker_py_len;

static const char *override(Arena *a, const char *name, const char *fallback)
{
    const char *value = getenv(name);
    return value && *value ? str_c(a, str(value)) : fallback;
}

void xw_paths(XRuntime *r, const PipeHost *host)
{
    Arena *a = &r->arena;
    const char *runtime = host->runtime_dir ? host->runtime_dir : "";
    const char *python = "python3", *qjs = "", *bundled = "yt-dlp";
    if (*runtime) {
#if defined(__ANDROID__)
        python = arena_fmt(a, "%s/libpipepy.so", host->exec_dir);
        qjs = arena_fmt(a, "%s/libpipeqjs.so", host->exec_dir);
        r->marker = arena_fmt(a, "%s/.ready", runtime);
        r->env[r->nenv++] = (XEnv){"PYTHONHOME", arena_fmt(a, "%s/python", runtime)};
        r->env[r->nenv++] = (XEnv){"LD_LIBRARY_PATH", host->exec_dir};
#elif defined(_WIN32)
        python = arena_fmt(a, "%s/python/python.exe", runtime);
        qjs = arena_fmt(a, "%s/qjs.exe", runtime);
#else
        python = arena_fmt(a, "%s/python/bin/python3", runtime);
        qjs = arena_fmt(a, "%s/qjs", runtime);
#endif
        bundled = arena_fmt(a, "%s/yt-dlp", runtime);
        r->ca = arena_fmt(a, "%s/cacert.pem", runtime);
    }
    r->python = override(a, "PIPE_PYTHON", python);
    r->qjs = override(a, "PIPE_QJS", qjs);
    r->bundled = override(a, "PIPE_YTDLP", bundled);
    r->cache = arena_fmt(a, "%s/player", host->cache_dir);
    r->code = arena_fmt(a, "%s/extractor/code", host->data_dir);
    r->root = arena_fmt(a, "%s/extractor", host->data_dir);
    u8 sum[32];
    if (!mbedtls_sha256(asset_worker_py, asset_worker_py_len, sum, 0)) {
        char hex[65];
        for (size_t i = 0; i < sizeof(sum); ++i)
            (void)snprintf(hex + 2 * i, 3, "%02x", (unsigned)sum[i]);
        r->script = arena_fmt(a, "%s/worker-%s.py", host->cache_dir, hex);
    }
}

bool xw_prepare(XRuntime *r)
{
    if (r->prepared && file_exists(r->script))
        return true;
    if (!r->script || (r->marker && !file_exists(r->marker)))
        return false;
    if (r->ca && file_exists(r->ca) && !getenv("SSL_CERT_FILE"))
        r->env[r->nenv++] = (XEnv){"SSL_CERT_FILE", r->ca};
    r->ca = NULL;
    r->prepared = dir_make(r->cache) && dir_make(r->code) &&
                  file_write_atomic(r->script, asset_worker_py, asset_worker_py_len);
    return r->prepared;
}

bool xw_start(XWorker *w, const XRuntime *r, const char *install, u64 deadline)
{
    Arena paths = {0};
    const char *ytdlp = r->bundled;
    bool usable = true;
    if (*install) {
        ytdlp = xu_path(&paths, r->root, install);
        usable = xu_lease(&w->lease, r->root, install, true) && file_exists(ytdlp);
    }
#if defined(__ANDROID__)
    const char *const isolated = "-sPu";  // -I would ignore PYTHONHOME
#else
    const char *const isolated = "-Iu";
#endif
    const char *const argv[] = {r->python, isolated, r->script, "--ytdlp", ytdlp,
                                "--qjs", r->qjs, "--cache", r->cache, "--code", r->code, NULL};
    w->live = usable && xp_start(&w->process, argv, r->env, r->nenv);
    arena_free(&paths);
    if (!w->live) {
        xl_drop(&w->lease);
        return false;
    }
    scopy(w->install, sizeof(w->install), install);
    w->deadline = deadline;
    return true;
}

void xw_stop(XWorker *w)
{
    xp_stop(&w->process);
    xl_drop(&w->lease);
    buf_free(&w->in);
    buf_free(&w->out);
    *w = (XWorker){0};
}

static bool ingest(XWorker *w, const char *block, size_t size,
                   bool (*line)(void *, XWorker *, const J *), void *ctx, Arena *parse)
{
    while (size) {
        const char *end = memchr(block, '\n', size);
        size_t n = end ? (size_t)(end - block) : size;
        if (n > 4 * 1024 * 1024 - w->in.n)
            return false;
        buf_add(&w->in, block, n);
        if (!end)
            break;
        const J *j = json_parse(parse, (Str){w->in.p, w->in.n});
        // Something that is no message is skipped; a line without an end is not (see the limit above).
        if (j && j->kind == J_OBJ && !line(ctx, w, j))
            return false;
        arena_reset(parse);
        w->in.n = 0;
        size -= n + 1;
        block += n + 1;
    }
    return true;
}

bool xw_step(XWorker *w, bool (*line)(void *, XWorker *, const J *), void *ctx)
{
    if (w->sent < w->out.n) {
        int n = xp_write(&w->process, w->out.p + w->sent, w->out.n - w->sent);
        if (n < 0)
            return false;
        w->sent += (size_t)n;
        if (w->sent == w->out.n)
            w->sent = w->out.n = 0;
    }
    Arena parse = {0};
    bool ok = true;
    for (int i = 0; i < 16; ++i) {
        char block[16384];
        int n = xp_read(&w->process, block, sizeof(block));
        ok = n >= 0 && (!n || ingest(w, block, (size_t)n, line, ctx, &parse));
        if (n <= 0 || !ok)
            break;
    }
    arena_free(&parse);
    return ok;
}

void xw_request(XWorker *w, u64 id, XKind kind, bool full, Str query, int offset)
{
    static const char *const op[] = {"search", "list", "resolve", "comments", "related", "suggest", "extra", "songs", "radio"};
    Buf *b = &w->out;
    buf_fmt(b, "{\"id\":%llu,\"op\":\"%s\"", (unsigned long long)id, op[kind]);
    bool near = kind == X_RELATED || kind == X_RADIO;
    if (near || kind == X_SUGGEST || kind == X_EXTRA) {
        buf_fmt(b, ",\"%s\":", near ? "url" : kind == X_EXTRA ? "what" : "lang");
        buf_json_str(b, str_cut(&query, '\t'));
    }
    buf_fmt(b, ",\"%s\":", kind == X_SEARCH || kind == X_SONGS || kind == X_SUGGEST ? "q" : near ? "title" : "url");
    buf_json_str(b, query);
    if (kind == X_RESOLVE)
        buf_fmt(b, ",\"stage\":\"%s\"}\n", full ? "full" : "quick");
    else
        buf_fmt(b, ",\"offset\":%d,\"count\":%d}\n", offset, kind == X_COMMENTS ? 20 : 24);
}

void xw_cancel(XWorker *w, u64 id)
{
    buf_fmt(&w->out, "{\"id\":0,\"op\":\"cancel\",\"target\":%llu}\n", (unsigned long long)id);
}

void xw_probe(XWorker *w)
{
    buf_str(&w->out, "{\"id\":1,\"op\":\"probe\"}\n");
}
