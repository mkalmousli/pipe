// The thread that reads state.json once and then writes it: at most every few seconds, always as a whole,
// through a temporary file. A file that cannot be read as JSON is kept as state.json.bad.
#include "store.h"

#include <stdlib.h>

#include "store_file.h"

enum { FILE_LIMIT = 16 << 20 };
#define SAVE_DELAY_NS ((u64)2000000000)

struct StoreFile {
    PipeHost *host;
    char *path;
    Thread thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    Buf loaded;        // written by the thread before `ready`
    atomic_bool ready, stopped;
    bool taken;        // main thread
    bool stop;         // under lock, like the next one
    Buf pending;
};

static void load(StoreFile *f)
{
    Buf text = {0};
    if (file_read(f->path, FILE_LIMIT, &text)) {
        Arena a = {0};
        const J *o = json_parse(&a, (Str){text.p, text.n});
        if (o && o->kind == J_OBJ) {
            f->loaded = text;
            text = (Buf){0};
        }
        arena_free(&a);
    }
    if (!f->loaded.p && file_exists(f->path)) {
        Buf bad = {0};
        buf_fmt(&bad, "%s.bad", f->path);
        LOGW("state.json is damaged, starting with defaults; the old file is kept as state.json.bad");
        file_rename(f->path, bad.p);
        buf_free(&bad);
    }
    buf_free(&text);
}

static void *run(void *arg)
{
    StoreFile *f = arg;
    load(f);
    atomic_store(&f->ready, true);
    f->host->wake(f->host);
    pthread_mutex_lock(&f->lock);
    for (;;) {
        if (f->pending.p) {
            Buf text = f->pending;
            f->pending = (Buf){0};
            pthread_mutex_unlock(&f->lock);
            if (!file_write_atomic(f->path, text.p, text.n))
                LOGW("state.json could not be written");
            buf_free(&text);
            pthread_mutex_lock(&f->lock);
            continue;
        }
        if (f->stop)
            break;
        pthread_cond_wait(&f->wake, &f->lock);
    }
    pthread_mutex_unlock(&f->lock);
    atomic_store(&f->stopped, true);
    return NULL;
}

void store_open(Store *s, PipeHost *host)
{
    StoreFile *f = NEW(StoreFile);
    f->host = host;
    Buf path = {0};
    buf_fmt(&path, "%s/state.json", host->data_dir);
    f->path = path.p;
    pthread_mutex_init(&f->lock, NULL);
    cond_init(&f->wake);
    atomic_init(&f->ready, false);
    atomic_init(&f->stopped, false);
    s->file = f;
    if (!thread_start(&f->thread, "store", run, f)) {
        atomic_store(&f->ready, true);
        atomic_store(&f->stopped, true);
    }
}

bool store_loaded(Store *s)
{
    StoreFile *f = s->file;
    if (!f || f->taken)
        return true;
    if (!atomic_load(&f->ready))
        return false;
    f->taken = true;
    if (f->loaded.p) {
        Arena a = {0};
        store_parse(s, json_parse(&a, (Str){f->loaded.p, f->loaded.n}));
        arena_free(&a);
    }
    return true;
}

void store_adopt(Store *s, const J *o)
{
    if (s->file)
        s->file->taken = true;
    store_parse(s, o);
}

static void save(Store *s)
{
    StoreFile *f = s->file;
    s->dirty = false;
    Buf text = {0};
    store_json(&text, s);
    pthread_mutex_lock(&f->lock);
    buf_free(&f->pending);
    f->pending = text;
    pthread_cond_signal(&f->wake);
    pthread_mutex_unlock(&f->lock);
}

u64 store_tick(Store *s, u64 now)
{
    if (!s->dirty || !s->file)
        return UINT64_MAX;
    u64 due = s->dirty_at + SAVE_DELAY_NS;
    if (now < due)
        return due - now;
    save(s);
    return UINT64_MAX;
}

void store_shutdown(Store *s, bool keep)
{
    StoreFile *f = s->file;
    if (!f)
        return;
    if (keep && s->dirty)
        save(s);
    pthread_mutex_lock(&f->lock);
    f->stop = true;
    pthread_cond_signal(&f->wake);
    pthread_mutex_unlock(&f->lock);
}

bool store_stopped(const Store *s)
{
    return !s->file || atomic_load(&s->file->stopped);
}

void store_file_free(StoreFile *f)
{
    if (!f)
        return;
    pthread_mutex_lock(&f->lock);
    f->stop = true;
    pthread_cond_signal(&f->wake);
    pthread_mutex_unlock(&f->lock);
    thread_join(&f->thread);
    buf_free(&f->loaded);
    buf_free(&f->pending);
    free(f->path);
    pthread_cond_destroy(&f->wake);
    pthread_mutex_destroy(&f->lock);
    free(f);
}
