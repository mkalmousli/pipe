// One thread that looks at the feed, downloads into <data>/cores/<build>.part and hands a complete,
// verified folder to the host. Everything it finds on disk is checked again before it is used.
#include <stdio.h>
#include "update.h"
#include "meta.h"
#include <stdlib.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#define CORE_FILE "core.dll"
#else
#include <unistd.h>
#ifdef __APPLE__
#define CORE_FILE "core.dylib"
#else
#define CORE_FILE "core.so"
#endif
#endif

#define SECOND 1000000000ull
#define HOUR (3600 * SECOND)

struct Update {
    PipeHost *host;
    Http *http;
    char *feed, *cores;
    u64 running, refused;       // refused: the host said no to it in this run
    pthread_mutex_t mu;         // guards status, poke
    pthread_cond_t cv;
    UpStatus status;
    bool poke;
    Cancel cancel;
    atomic_bool done;
    Thread thread;
};

// ---- status ----
static void set_state(Update *u, UpState s, const CoreMeta *m, const char *problem) {
    pthread_mutex_lock(&u->mu);
    u->status.state = s;
    u->status.progress = 0;
    if (m) {
        u->status.build = m->build;
        scopy(u->status.version, sizeof u->status.version, m->version);
    }
    scopy(u->status.problem, sizeof u->status.problem, problem ? problem : "");
    if (s == UP_IDLE || s == UP_FAILED) u->status.checked_at = wall_s();
    pthread_mutex_unlock(&u->mu);
    u->host->wake(u->host);
}

static void set_progress(Update *u, float p) {
    pthread_mutex_lock(&u->mu);
    bool show = p - u->status.progress >= 0.01f || p >= 1;
    if (show) u->status.progress = p;
    pthread_mutex_unlock(&u->mu);
    if (show) u->host->wake(u->host);
}

// ---- download ----
static FILE *open_file(const char *path, bool append) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = NEW_N(wchar_t, n);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n);
    FILE *f = _wfopen(w, append ? L"ab" : L"wb");
    free(w);
    return f;
#else
    return fopen(path, append ? "abe" : "wbe");
#endif
}

static bool close_synced(FILE *f) {
    bool ok = !fflush(f);
#ifdef _WIN32
    ok = ok && !_commit(_fileno(f));
#else
    ok = ok && !fsync(fileno(f));
#endif
    return !fclose(f) && ok;
}

typedef struct Sink {
    Update *u;
    const HttpResponse *resp;
    const char *path;
    FILE *f;
    u64 have, size, asked_from;
    bool started, failed;
} Sink;

static bool sink_add(void *ctx, const u8 *p, size_t n) {
    Sink *s = ctx;
    if (!s->started) {
        s->started = true;
        bool resumed = s->resp->status == 206 && s->asked_from;
        if (s->resp->status != 200 && !resumed) return false;
        if (!resumed) s->have = 0;   // the server sends the whole file
        s->f = open_file(s->path, resumed);
        if (!s->f) s->failed = true;
    }
    if (s->failed) return false;
    if (n > s->size - s->have) return false;   // more than was signed
    if (fwrite(p, 1, n, s->f) != n) return s->failed = true, false;
    s->have += n;
    set_progress(s->u, (float)((double)s->have / (double)s->size));
    return true;
}

static bool download(Update *u, const CoreMeta *m, const char *path, char *err, size_t err_len) {
    i64 have = file_size(path);
    if (have == (i64)m->size) return true;
    if (have < 0 || have > (i64)m->size) have = 0;
    Arena a = {0};
    HttpResponse resp = {0};
    HttpRequest rq = {.url = arena_fmt(&a, "%s/%s", u->feed, m->file), .range_from = have, .range_to = have ? -1 : 0, .timeout_ms = 30000, .cancel = &u->cancel};
    Sink s = {.u = u, .resp = &resp, .path = path, .have = (u64)have, .size = m->size, .asked_from = (u64)have};
    HttpError e = http_stream(u->http, &rq, &resp, sink_add, &s);
    bool closed = !s.f || close_synced(s.f);
    if (s.failed || !closed) scopy(err, err_len, "cannot write the download (disk full?)");
    else if (e != HTTP_OK && !s.started) scopy(err, err_len, http_error_text(e));
    else if (resp.status != 200 && resp.status != 206) {
        scopy(err, err_len, arena_fmt(&a, "the feed answered %d for the download", resp.status));
        if (resp.status == 416) file_remove(path);
    } else if (s.have != m->size) scopy(err, err_len, "the download was cut off");
    buf_free(&resp.body);
    arena_free(&a);
    return file_size(path) == (i64)m->size;
}

// ---- one look at the feed ----
static bool complete(const Update *u, const CoreMeta *m, const char *dir) {
    Arena a = {0};
    Buf text = {0};
    CoreMeta there;
    bool ok = file_read(arena_fmt(&a, "%s/core.meta", dir), 4096, &text) &&
              meta_verify((Str){text.p, text.n}, PIPE_UPDATE_KEY, &there, NULL, 0) &&
              there.build == m->build && !strcmp(there.platform, u->host->platform) &&
              meta_check_file(&there, arena_fmt(&a, "%s/" CORE_FILE, dir));
    buf_free(&text);
    arena_free(&a);
    return ok;
}

// Puts a verified <data>/cores/<build> in place. meta_text is what the feed signed.
static bool fetch_core(Update *u, const CoreMeta *m, Str meta_text, const char *dir, char *err, size_t err_len) {
    if (complete(u, m, dir)) return true;
    Arena a = {0};
    Buf old = {0};
    bool ok = false;
    const char *part = arena_fmt(&a, "%s.part", dir), *file = arena_fmt(&a, "%s/" CORE_FILE, part);
    const char *meta = arena_fmt(&a, "%s/core.meta", part);
    // Only bytes of the very same file may be continued.
    if (!file_read(meta, 4096, &old) || !str_eq((Str){old.p, old.n}, meta_text)) dir_remove(part);
    if (!dir_make(part) || !file_write_atomic(meta, meta_text.p, meta_text.n)) {
        scopy(err, err_len, "cannot write to the data folder");
        goto out;
    }
    if (!download(u, m, file, err, err_len)) goto out;
    if (!meta_check_file(m, file)) {
        dir_remove(part);
        scopy(err, err_len, "the download is damaged");
        goto out;
    }
    if (file_exists(dir)) dir_remove(dir);   // it is there but not complete
    ok = file_rename(part, dir);
    if (!ok) scopy(err, err_len, "cannot move the download into place");
out:
    buf_free(&old);
    arena_free(&a);
    return ok;
}

// Waits for the host's verdict. Taking over ends this core, and with it this thread.
static bool hand_over(Update *u, const CoreMeta *m, const char *dir) {
    if (u->host->offer_core(u->host, dir)) return false;
    set_state(u, UP_HANDED_OVER, m, NULL);
    for (;;) {
        sleep_ns(SECOND / 20);
        if (atomic_load(&u->cancel.stop)) return true;
        int s = u->host->swap_state(u->host);
        if (s == PIPE_SWAP_REJECTED) return false;
        if (s == PIPE_SWAP_DONE) return true;
    }
}

typedef enum { LOOK_NOTHING, LOOK_CHANGED, LOOK_FAILED } Look;

static Look look(Update *u) {
    char err[160] = "";
    CoreMeta m = {0};
    Arena a = {0};
    HttpResponse resp = {0};
    Look result = LOOK_FAILED;
    set_state(u, UP_CHECKING, NULL, NULL);
    HttpRequest rq = {.url = arena_fmt(&a, "%s/core-%s.meta", u->feed, u->host->platform), .headers = "Cache-Control: no-cache\r\n", .max_body = 4096, .cancel = &u->cancel};
    HttpError e = http_fetch(u->http, &rq, &resp);
    Str text = {resp.body.p, resp.body.n};
    if (e != HTTP_OK) scopy(err, sizeof err, http_error_text(e));
    else if (resp.status != 200) scopy(err, sizeof err, arena_fmt(&a, "the feed answered %d", resp.status));
    else if (!meta_verify(text, PIPE_UPDATE_KEY, &m, err, sizeof err)) {}
    else if (strcmp(m.platform, u->host->platform)) scopy(err, sizeof err, "the feed names another platform");
    else if (m.build <= u->running) result = LOOK_NOTHING;
    else if (m.abi != u->host->abi) {
        scopy(err, sizeof err, "a newer version needs a new installation of the program");
        result = LOOK_NOTHING;
    } else if (m.build == u->refused || file_exists(arena_fmt(&a, "%s/bad-%llu", u->cores, (unsigned long long)m.build))) {
        scopy(err, sizeof err, "the newest version does not run on this device");
        result = LOOK_NOTHING;
    } else {
        const char *dir = arena_fmt(&a, "%s/%llu", u->cores, (unsigned long long)m.build);
        set_state(u, UP_DOWNLOADING, &m, NULL);
        if (fetch_core(u, &m, text, dir, err, sizeof err)) {
            result = LOOK_CHANGED;
            if (!hand_over(u, &m, dir)) {
                u->refused = m.build;
                scopy(err, sizeof err, "the newest version does not run on this device");
                result = LOOK_NOTHING;
            }
        }
    }
    if (result == LOOK_NOTHING) set_state(u, UP_IDLE, NULL, err);
    if (result == LOOK_FAILED) {
        set_state(u, UP_FAILED, NULL, err);
        if (!atomic_load(&u->cancel.stop)) LOGW("update: %s", err);
    }
    buf_free(&resp.body);
    arena_free(&a);
    return result;
}

// ---- the thread ----
static void *update_main(void *arg) {
    Update *u = arg;
    u64 wait = 5 * SECOND;   // the start belongs to the picture on the screen
    u64 quiet = HOUR, retry = 60 * SECOND;
    while (!atomic_load(&u->cancel.stop)) {
        u64 until = now_ns() + wait;
        pthread_mutex_lock(&u->mu);
        while (!u->poke && !atomic_load(&u->cancel.stop)) {
            u64 now = now_ns();
            if (now >= until) break;
            cond_wait_ns(&u->cv, &u->mu, until - now);
        }
        u->poke = false;
        pthread_mutex_unlock(&u->mu);
        if (atomic_load(&u->cancel.stop)) break;
        switch (look(u)) {
        case LOOK_NOTHING: wait = quiet; quiet = MIN(quiet + quiet / 2, 6 * HOUR); retry = 60 * SECOND; break;
        case LOOK_CHANGED: wait = quiet = HOUR; retry = 60 * SECOND; break;
        case LOOK_FAILED: wait = retry; retry = MIN(retry * 2, HOUR); break;
        }
    }
    atomic_store(&u->done, true);
    return NULL;
}

Update *update_new(PipeHost *host, Http *http, const char *feed, u64 running_build) {
    Update *u = NEW(Update);
    u->host = host;
    u->http = http;
    u->running = running_build;
    pthread_mutex_init(&u->mu, NULL);
    cond_init(&u->cv);
    atomic_store(&u->done, true);
    Buf cores = {0};
    buf_fmt(&cores, "%s/cores", host->data_dir);
    u->cores = cores.p;
    u->feed = xstrdup(feed ? feed : "");
    for (size_t n = strlen(u->feed); n && u->feed[n - 1] == '/';) u->feed[--n] = 0;
    u8 any = 0;
    for (int i = 0; i < 32; i++) any |= PIPE_UPDATE_KEY[i];
    if (!u->feed[0] || !any) return u;   // UP_OFF
    u->status.state = UP_IDLE;
    atomic_store(&u->done, false);
    if (!thread_start(&u->thread, "pipe-update", update_main, u)) {
        atomic_store(&u->done, true);
        u->status.state = UP_FAILED;
        scopy(u->status.problem, sizeof u->status.problem, "cannot start a thread");
    }
    return u;
}

void update_shutdown(Update *u) {
    atomic_store(&u->cancel.stop, true);
    pthread_mutex_lock(&u->mu);
    pthread_cond_signal(&u->cv);
    pthread_mutex_unlock(&u->mu);
}

bool update_stopped(const Update *u) { return atomic_load(&u->done); }

void update_free(Update *u) {
    if (!u) return;
    update_shutdown(u);
    thread_join(&u->thread);
    pthread_cond_destroy(&u->cv);
    pthread_mutex_destroy(&u->mu);
    free(u->feed);
    free(u->cores);
    free(u);
}

void update_check_now(Update *u) {
    pthread_mutex_lock(&u->mu);
    u->poke = true;
    pthread_cond_signal(&u->cv);
    pthread_mutex_unlock(&u->mu);
}

UpStatus update_status(const Update *u) {
    Update *w = (Update *)(uintptr_t)u;
    pthread_mutex_lock(&w->mu);
    UpStatus s = u->status;
    pthread_mutex_unlock(&w->mu);
    return s;
}
