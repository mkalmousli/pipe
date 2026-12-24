#include "range_int.h"

#include <stdlib.h>

static const i64 MAX_REQUEST = 10 * 1024 * 1024;        // googlevideo slows down or refuses bigger ones
static const u64 MS = 1000000, LINKS_LIMIT = 60000 * 1000000ull, NETWORK_LIMIT = 180000 * 1000000ull,
                 FIRST_LIMIT = 20000 * 1000000ull;      // no byte ever came: the address is wrong, say so sooner

static Slot *find(Range *r, i64 block)
{
    for (int i = 0; i < r->n_slots; i++)
        if (r->slots[i].block == block)
            return &r->slots[i];
    return NULL;
}

static int ahead(const Range *r) { return r->n_slots - 2; }

// An unused slot, or the one that was not touched for longest outside the reader's window.
static Slot *take_slot(Range *r, i64 block)
{
    i64 at = r->reader / BLOCK;
    Slot *best = NULL;
    for (int i = 0; i < r->n_slots; i++) {
        Slot *s = &r->slots[i];
        if (s->owner >= 0)
            continue;
        if (s->block < 0) {
            best = s;
            break;
        }
        if ((s->block < at - 1 || s->block >= at + ahead(r)) && (!best || s->used < best->used))
            best = s;
    }
    if (!best)
        return NULL;
    if (!best->data)
        best->data = xalloc(BLOCK);
    best->block = block;
    best->filled = 0;
    best->full = false;
    best->used = ++r->tick;
    return best;
}

static void meter(Range *r, size_t bytes)
{
    u64 now = now_ns();
    r->meter_ns += now - r->meter_from;
    r->meter_from = now;
    r->meter_bytes += bytes;
    if (r->meter_ns < 300 * MS)
        return;
    i64 sample = (i64)((double)r->meter_bytes * 1e9 / (double)r->meter_ns);
    r->speed = r->speed ? (r->speed * 6 + sample * 4) / 10 : sample;
    r->meter_ns = r->meter_bytes = 0;
}

// Claims the first gap in the window. Requests grow with the throughput, so that one lasts about 1.5 s.
static bool pick(Range *r, int me)
{
    Worker *w = &r->workers[me];
    i64 at = r->reader / BLOCK, first = -1, wanted = CLAMP(r->speed * 3 / 2, BLOCK, MAX_REQUEST) / BLOCK;
    Slot *s = NULL;
    for (i64 b = at; b < at + ahead(r); b++) {
        if (r->size >= 0 && b * BLOCK >= r->size)
            break;
        s = find(r, b);
        if (!s || (!s->full && s->owner < 0)) {
            first = b;
            break;
        }
    }
    if (first < 0)
        return false;
    i64 pos = first * BLOCK + (s ? s->filled : 0);
    if (r->dead && pos >= r->limit) {
        if (r->bad - pos <= BORDER)
            return false;
        r->limit = pos + (r->bad - pos) / 2;
    }
    if (!s && !(s = take_slot(r, first)))
        return false;
    s->owner = me;
    w->start = w->pos = pos;
    i64 last = first;
    while (last + 1 < at + ahead(r) && last + 1 - first < wanted && !find(r, last + 1)) {
        if (r->size >= 0 && (last + 1) * BLOCK >= r->size)
            break;
        Slot *more = take_slot(r, last + 1);
        if (!more)
            break;
        more->owner = me;
        last++;
    }
    w->end = (last + 1) * BLOCK;
    if (r->size >= 0)
        w->end = MIN(w->end, r->size);
    if (r->dead)
        w->end = MIN(w->end, r->limit);
    w->asked = w->end;
    return true;
}

static void release(Range *r, int me, i64 from_block)
{
    for (int i = 0; i < r->n_slots; i++) {
        Slot *s = &r->slots[i];
        if (s->owner != me || s->block < from_block)
            continue;
        s->owner = -1;
        if (!s->filled)
            s->block = -1;
    }
}

// First look at the answer. Refused answers carry an error page, not data.
static bool check_answer(Range *r, Worker *w)
{
    int status = w->resp.status;
    i64 total = status == 206 ? w->resp.total : status == 200 ? w->resp.content_length : -1;
    if (status != 200 && status != 206)
        return false;
    if (total >= 0 && r->size >= 0 && total != r->size) {
        LOGW("media: the new link leads to a different file (%lld instead of %lld bytes)", (long long)total,
             (long long)r->size);
        w->refused = true;
        return false;
    }
    if (total >= 0)
        r->size = total, w->end = MIN(w->end, total);
    w->skip = status == 200 ? w->pos : 0;
    r->plain = status == 200;
    pthread_cond_broadcast(&r->data);
    return true;
}

// Without ranges the request must go on past the claimed blocks: claim the next, or wait for the reader.
static bool extend(Range *r, int me)
{
    Worker *w = &r->workers[me];
    while (!r->stop && !atomic_load(&w->cancel.stop)) {
        i64 b = w->end / BLOCK;
        Slot *s = find(r, b);
        if (s && s->block < r->reader / BLOCK - 1)
            s->block = -1;                // a stale copy
        else if (s)
            return false;
        s = take_slot(r, b);
        if (s) {
            s->owner = me;
            w->end += BLOCK;
            if (r->size >= 0)
                w->end = MIN(w->end, r->size);
            return true;
        }
        cond_wait_ns(&r->work, &r->lock, 100 * MS);
    }
    return false;
}

static bool on_data(void *ctx, const u8 *p, size_t n)
{
    Worker *w = ctx;
    Range *r = w->r;
    int me = (int)(w - r->workers);
    bool go = true;
    pthread_mutex_lock(&r->lock);
    if (!w->checked) {
        w->checked = true;
        go = check_answer(r, w);
    }
    if (go)
        meter(r, n);
    if (go && w->skip) {
        size_t drop = (size_t)MIN((i64)n, w->skip);
        w->skip -= (i64)drop;
        p += drop;
        n -= drop;
    }
    while (go && n) {
        bool done = w->pos >= w->end;
        if (r->stop || (done && (!r->plain || (r->size >= 0 && w->pos >= r->size) || !extend(r, me)))) {
            go = false;
            break;
        }
        Slot *s = find(r, w->pos / BLOCK);
        if (!s || s->owner != me) {
            go = false;
            break;
        }
        int part = (int)MIN((i64)n, MIN(w->end - w->pos, BLOCK - s->filled));
        // The owner alone touches bytes behind `filled`, so the copy needs no lock.
        pthread_mutex_unlock(&r->lock);
        memcpy(s->data + s->filled, p, (size_t)part);
        pthread_mutex_lock(&r->lock);
        s->filled += part;
        w->pos += part;
        r->received += (u64)part;
        r->fails = 0;
        r->trouble_since = r->retry_at = 0;
        if (s->filled == BLOCK || (r->size >= 0 && w->pos >= r->size)) {
            s->full = true;
            s->owner = -1;
        }
        p += part;
        n -= (size_t)part;
        pthread_cond_broadcast(&r->data);
    }
    pthread_mutex_unlock(&r->lock);
    return go;
}

static void trouble(Range *r) { r->trouble_since = r->trouble_since ? r->trouble_since : now_ns(); }

static void finish(Range *r, Worker *w, HttpError e)
{
    int status = w->resp.status;
    bool good = status == 200 || status == 206;
    if (e == HTTP_OK && good && !w->checked)
        check_answer(r, w);               // an empty body
    if (w->refused || (e != HTTP_TIMEOUT && (status == 401 || status == 403 || status == 404 || status == 410))) {
        if (w->url_gen == r->url_gen) {
            r->bad = r->dead ? MIN(r->bad, w->asked) : w->asked;
            r->limit = MIN(w->start + (w->asked - w->start) / 2, r->bad);
            if (w->asked - w->start <= BORDER)
                r->limit = MIN(r->limit, w->start);
            r->dead = true;
            trouble(r);
        }
    } else if (status == 416) {
        r->size = w->resp.total >= 0 ? w->resp.total : r->size >= 0 ? r->size : w->pos;
    } else if (e == HTTP_OK && good) {
        if (r->size < 0 && (r->plain || w->pos < w->end)) {   // no length was announced: the end of the data is the end
            r->size = w->pos;
            Slot *s = find(r, w->pos / BLOCK);
            if (s)
                s->full = true;
        } else if (w->pos == w->start && w->start < w->end) {
            trouble(r);                   // an answer without data must not be asked for in a tight loop
            r->retry_at = now_ns() + 500 * MS;
        }
    } else if (e != HTTP_CANCELLED || !good) {
        if (e == HTTP_CANCELLED && !status)
            return;                       // stopped by us before the answer
        trouble(r);
        u64 wait = MIN(250u << MIN(r->fails, 4), 4000u);
        r->fails++;
        r->retry_at = now_ns() + wait * MS;
        LOGI("media: request failed (%s, status %d), next try in %d ms", http_error_text(e), status, (int)wait);
    }
}

static void *worker_main(void *arg)
{
    Worker *w = arg;
    Range *r = w->r;
    int me = (int)(w - r->workers);
    pthread_mutex_lock(&r->lock);
    while (!r->stop) {
        u64 now = now_ns();
        if (!r->dead && r->retry_at > now) {
            cond_wait_ns(&r->work, &r->lock, r->retry_at - now);
            continue;
        }
        if ((r->plain && r->active) || !pick(r, me)) {
            pthread_cond_wait(&r->work, &r->lock);
            continue;
        }
        char *url = xstrdup(r->url), *headers = xstrdup(r->headers);
        w->url_gen = r->url_gen;
        w->busy = true;
        w->checked = w->refused = false;
        w->resp = (HttpResponse){0};
        atomic_store(&w->cancel.stop, false);
        r->requests++;
        if (!r->active++)
            r->meter_from = now;
        HttpRequest rq = {.url = url, .headers = headers, .range_from = w->pos, .range_to = w->end - 1,
                          .cancel = &w->cancel};
        pthread_mutex_unlock(&r->lock);
        HttpError e = http_stream(r->http, &rq, &w->resp, on_data, w);
        buf_free(&w->resp.body);
        free(url);
        free(headers);
        pthread_mutex_lock(&r->lock);
        meter(r, 0);
        r->active--;
        w->busy = false;
        finish(r, w, e);
        release(r, me, 0);
        pthread_cond_broadcast(&r->data);
        pthread_cond_broadcast(&r->work);
    }
    pthread_mutex_unlock(&r->lock);
    return NULL;
}

Range *range_open(Http *http, const char *url, const char *headers, size_t cache_bytes)
{
    Range *r = NEW(Range);
    r->http = http;
    r->url = xstrdup(url);
    r->headers = xstrdup(headers ? headers : "");
    r->size = -1;
    r->n_slots = (int)CLAMP(cache_bytes / BLOCK, (size_t)MIN_SLOTS, (size_t)MAX_SLOTS);
    for (int i = 0; i < r->n_slots; i++)
        r->slots[i].block = r->slots[i].owner = -1;
    pthread_mutex_init(&r->lock, NULL);
    cond_init(&r->work);
    cond_init(&r->data);
    int started = 0;
    for (int i = 0; i < WORKERS; i++) {
        r->workers[i].r = r;
        started += thread_start(&r->workers[i].thread, "pipe-range", worker_main, &r->workers[i]);
    }
    if (!started)
        r->stop = true;
    return r;
}

void range_set_url(Range *r, const char *url, const char *headers)
{
    pthread_mutex_lock(&r->lock);
    if (r->dead || strcmp(r->url, url) || strcmp(r->headers, headers ? headers : "")) {
        free(r->url);
        free(r->headers);
        r->url = xstrdup(url);
        r->headers = xstrdup(headers ? headers : "");
        r->url_gen++;
        r->dead = false;
        r->retry_at = 0;
        r->fails = 0;
        pthread_cond_broadcast(&r->work);
    }
    pthread_mutex_unlock(&r->lock);
}

// Makes sure somebody fetches the block the reader waits for, now.
static void demand(Range *r, i64 pos)
{
    i64 b = pos / BLOCK;
    Slot *s = find(r, b);
    if (s && s->owner >= 0) {
        Worker *w = &r->workers[s->owner];
        if (pos - w->pos <= 2 * BLOCK)
            return;                       // it will be here in a moment
        w->end = b * BLOCK;
        release(r, s->owner, b);
    }
    pthread_cond_broadcast(&r->work);
    if (r->dead || r->retry_at > now_ns())
        return;
    if (r->plain) {
        for (int i = 0; i < WORKERS; i++)
            if (r->workers[i].busy && pos < r->workers[i].pos)
                atomic_store(&r->workers[i].cancel.stop, true);
        return;
    }
    int far = -1;
    i64 distance = -1;
    for (int i = 0; i < WORKERS; i++) {
        Worker *w = &r->workers[i];
        if (!w->busy)
            return;
        i64 d = w->pos > pos ? w->pos - pos : pos - w->pos;
        if (d > distance)
            distance = d, far = i;
    }
    if (far >= 0)
        atomic_store(&r->workers[far].cancel.stop, true);
}

static int failure(Range *r)
{
    if (r->dead)
        trouble(r);                       // data from before the border may have reset it
    if (r->stop || r->interrupt || !r->trouble_since)
        return r->stop || r->interrupt ? RANGE_INTERRUPTED : 0;
    u64 limit = r->dead ? LINKS_LIMIT : r->received ? NETWORK_LIMIT : FIRST_LIMIT;
    return now_ns() - r->trouble_since < limit ? 0 : r->dead ? RANGE_LINKS : RANGE_NETWORK;
}

int range_read(Range *r, i64 pos, u8 *buf, int n)
{
    if (pos < 0 || n <= 0)
        return RANGE_EOF;
    pthread_mutex_lock(&r->lock);
    int result = RANGE_INTERRUPTED;
    bool asked = false;
    while (!r->stop && !r->interrupt) {
        if (r->size >= 0 && pos >= r->size) {
            result = RANGE_EOF;
            break;
        }
        const bool moved = pos / BLOCK != r->reader / BLOCK;
        r->reader = pos;
        Slot *s = find(r, pos / BLOCK);
        int off = (int)(pos % BLOCK);
        if (s && s->filled > off) {
            result = MIN(n, s->filled - off);
            s->used = ++r->tick;
            memcpy(buf, s->data + off, (size_t)result);
            r->reader = pos + result;
            if (moved || r->reader / BLOCK != pos / BLOCK)
                pthread_cond_broadcast(&r->work);
            break;
        }
        if ((result = failure(r)))
            break;
        // A cancelled worker needs a moment to come back, so do not cancel the next one at every wake-up.
        if (!asked)
            demand(r, pos);
        asked = cond_wait_ns(&r->data, &r->lock, 250 * MS);
    }
    pthread_mutex_unlock(&r->lock);
    return result;
}

i64 range_size(Range *r)
{
    pthread_mutex_lock(&r->lock);
    while (r->size < 0 && !failure(r) && !r->received)
        cond_wait_ns(&r->data, &r->lock, 250 * MS);
    i64 size = r->size;
    pthread_mutex_unlock(&r->lock);
    return size;
}

void range_interrupt(Range *r, bool on)
{
    pthread_mutex_lock(&r->lock);
    r->interrupt = on;
    pthread_cond_broadcast(&r->data);
    pthread_mutex_unlock(&r->lock);
}

RangeInfo range_info(Range *r)
{
    pthread_mutex_lock(&r->lock);
    RangeInfo i = {r->size, r->speed, r->dead, r->requests, r->received};
    pthread_mutex_unlock(&r->lock);
    return i;
}

void range_stop(Range *r)
{
    pthread_mutex_lock(&r->lock);
    r->stop = true;
    for (int i = 0; i < WORKERS; i++)
        atomic_store(&r->workers[i].cancel.stop, true);
    pthread_cond_broadcast(&r->work);
    pthread_cond_broadcast(&r->data);
    pthread_mutex_unlock(&r->lock);
}

void range_free(Range *r)
{
    if (!r)
        return;
    range_stop(r);
    for (int i = 0; i < WORKERS; i++)
        thread_join(&r->workers[i].thread);
    for (int i = 0; i < MAX_SLOTS; i++)
        free(r->slots[i].data);
    pthread_cond_destroy(&r->work);
    pthread_cond_destroy(&r->data);
    pthread_mutex_destroy(&r->lock);
    free(r->url);
    free(r->headers);
    free(r);
}
