#include "hls_int.h"

// Moves the new list onto the time line of the old one, so positions stay valid while the window slides.
static void align(const HlsList *old, HlsList *now)
{
    if (!old->n_seg || !now->n_seg)
        return;
    const HlsSegment *last = &old->seg[old->n_seg - 1];
    i64 first = now->seg[0].seq, shift = last->start_us + last->dur_us;
    if (first <= last->seq && first >= old->seg[0].seq) {
        shift = old->seg[first - old->seg[0].seq].start_us;
    } else if (first < old->seg[0].seq && old->seg[0].seq - first < now->n_seg) {
        shift = old->seg[0].start_us - now->seg[old->seg[0].seq - first].start_us;
    } else if (first > last->seq) {
        shift += MIN(first - last->seq - 1, 100000) * now->target_us;
    }
    for (int i = 0; i < now->n_seg; i++)
        now->seg[i].start_us += shift;
    now->total_us += shift;
}

static void load_list(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    u32 gen = h->url_gen;
    char *url = xstrdup(h->url), *headers = xstrdup(h->headers);
    atomic_store(&h->cancel.stop, h->stop);
    pthread_mutex_unlock(&h->lock);
    HttpRequest rq = {.url = url, .headers = headers, .max_body = PLAYLIST_MAX, .cancel = &h->cancel};
    HttpResponse resp = {0};
    HttpError e = http_fetch(h->http, &rq, &resp);
    Arena arena = {0};
    HlsList list;
    bool good = e == HTTP_OK && resp.status == 200 &&
                hls_parse_list(&arena, (Str){resp.body.p, resp.body.n}, resp.final_url[0] ? resp.final_url : url, &list);
    if (good) {
        hls_fine(h);
        pthread_mutex_lock(&h->lock);
        align(&h->list, &list);
        h->changed = !h->list.n_seg || list.n_seg != h->list.n_seg ||
                     (list.n_seg && list.seg[0].seq != h->list.seg[0].seq);
        Arena old = h->arena;
        h->arena = arena;
        h->list = list;
        h->loaded_gen = gen;
        h->loaded_at = now_ns();
        h->ready = true;
        pthread_cond_broadcast(&h->data);
        pthread_mutex_unlock(&h->lock);
        arena_free(&old);
    } else {
        arena_free(&arena);
        hls_failed(h, resp.status == 200 ? 0 : resp.status, e, gen, false);
    }
    buf_free(&resp.body);
    free(url);
    free(h->job_headers);
    h->job_headers = headers;
}

static const HlsSegment *segment(const HlsList *l, i64 seq)
{
    if (!l->n_seg || seq < l->seg[0].seq || seq - l->seg[0].seq >= l->n_seg)
        return NULL;
    return &l->seg[seq - l->seg[0].seq];
}

static void resolve_seek(Hls *h)
{
    const HlsList *l = &h->list;
    int i = 0;
    if (h->seek_us < 0 && !l->ended) {
        i64 edge = l->total_us - 3 * l->target_us;
        for (i = MAX(l->n_seg - 1, 0); i > 0 && l->seg[i].start_us > edge; i--) {}
    } else {
        while (i + 1 < l->n_seg && l->seg[i + 1].start_us <= h->seek_us)
            i++;
    }
    h->next_seq = l->n_seg ? l->seg[i].seq : 0;
    h->seeking = false;
    h->run_open = h->run_end = h->over = false;
    h->job_done = 0;
}

// Decides what to do next, under the lock. NULL: wait or reload.
static const HlsSegment *next_segment(Hls *h, bool *reload)
{
    const HlsList *l = &h->list;
    u64 age = now_ns() - h->loaded_at, period = (u64)MAX(l->target_us, 1000000) * 1000;
    const HlsSegment *s = segment(l, h->next_seq);
    *reload = h->loaded_gen != h->url_gen || (!l->ended && !s && age > (h->changed ? period : period / 2));
    if (*reload)
        return NULL;
    if (!s && l->n_seg && !l->ended && (h->next_seq < l->seg[0].seq || h->next_seq > l->seg[l->n_seg - 1].seq + 100)) {
        h->next_seq = l->seg[0].seq;      // fell out of the live window, or the server started over
        h->job_done = 0;
        s = &l->seg[0];
    }
    return s;
}

static void *loader_main(void *arg)
{
    Hls *h = arg;
    load_list(h);
    pthread_mutex_lock(&h->lock);
    while (!h->stop) {
        if (!h->ready) {
            pthread_mutex_unlock(&h->lock);
            load_list(h);
            pthread_mutex_lock(&h->lock);
            continue;
        }
        if (h->seeking)
            resolve_seek(h);
        if (h->run_end) {
            pthread_cond_wait(&h->work, &h->lock);
            continue;
        }
        bool reload;
        const HlsSegment *s = next_segment(h, &reload);
        if (reload) {
            pthread_mutex_unlock(&h->lock);
            load_list(h);
            pthread_mutex_lock(&h->lock);
            continue;
        }
        if (!s) {
            if (h->list.ended) {
                h->run_end = h->over = true;
                pthread_cond_broadcast(&h->data);
            } else {
                cond_wait_ns(&h->work, &h->lock, 200 * MS);
            }
            continue;
        }
        const HlsMap *map = s->map >= 0 ? &h->list.maps[s->map] : NULL;
        bool same_map = !map ? !h->run_map_url : h->run_map_url && !strcmp(map->url, h->run_map_url);
        if (h->run_open && (s->disc != h->run_disc || (!same_map && !h->job_done))) {
            h->run_end = true;
            pthread_cond_broadcast(&h->data);
            continue;
        }
        h->job_gen = h->seek_gen;
        atomic_store(&h->cancel.stop, false);
        const HlsList list = h->list;     // the arena only changes in this thread
        bool opening = !h->run_open;
        i64 seq = h->next_seq;
        if (opening) {
            h->run_start_us = s->start_us;
            h->run_disc = s->disc;
        }
        pthread_mutex_unlock(&h->lock);
        bool good = true;
        if (opening && map) {
            h->job_done = 0;
            good = hls_load_part(h, map->url, map->from, map->len, map->key >= 0 ? &list.keys[map->key] : NULL, seq);
            // A broken init section is loaded again from the start: drop what came of it.
            pthread_mutex_lock(&h->lock);
            if (!good && h->job_gen == h->seek_gen)
                h->fill = 0;
            pthread_mutex_unlock(&h->lock);
            h->job_done = 0;
        }
        if (good) {
            pthread_mutex_lock(&h->lock);
            free(h->run_map_url);
            h->run_map_url = map ? xstrdup(map->url) : NULL;
            h->run_open = h->job_gen == h->seek_gen;
            pthread_mutex_unlock(&h->lock);
            int fails = h->fails;
            good = hls_load_part(h, s->url, s->from, s->len, s->key >= 0 ? &list.keys[s->key] : NULL, seq);
            if (!good && !list.ended && fails >= 3 && !h->dead)
                good = true;              // live goes on without this segment
        }
        pthread_mutex_lock(&h->lock);
        if (good && h->job_gen == h->seek_gen) {
            h->next_seq = seq + 1;
            h->job_done = 0;
        }
    }
    pthread_mutex_unlock(&h->lock);
    return NULL;
}

Hls *hls_open(Http *http, const char *url, const char *headers)
{
    Hls *h = NEW(Hls);
    h->http = http;
    h->url = xstrdup(url);
    h->headers = xstrdup(headers ? headers : "");
    h->fifo = xalloc(HLS_FIFO);
    pthread_mutex_init(&h->lock, NULL);
    cond_init(&h->work);
    cond_init(&h->data);
    h->seeking = true;
    if (!thread_start(&h->thread, "pipe-hls", loader_main, h))
        h->gave_up = true;
    return h;
}

void hls_set_url(Hls *h, const char *url, const char *headers)
{
    pthread_mutex_lock(&h->lock);
    if (h->dead || strcmp(url, h->url)) {
        free(h->url);
        free(h->headers);
        h->url = xstrdup(url);
        h->headers = xstrdup(headers ? headers : "");
        h->url_gen++;
        h->dead = h->gave_up = false;
        h->trouble_since = 0;
        h->fails = 0;
        pthread_cond_broadcast(&h->work);
    }
    pthread_mutex_unlock(&h->lock);
}

bool hls_ready(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    while (!h->ready && !h->stop && !h->interrupt && !h->gave_up)
        pthread_cond_wait(&h->data, &h->lock);
    bool ready = h->ready && !h->stop;
    pthread_mutex_unlock(&h->lock);
    return ready;
}

void hls_seek(Hls *h, i64 us)
{
    pthread_mutex_lock(&h->lock);
    h->seek_us = us;
    h->seeking = true;
    h->seek_gen++;
    h->head = h->fill = 0;
    h->run_open = h->run_end = h->over = false;
    atomic_store(&h->cancel.stop, true);
    pthread_cond_broadcast(&h->work);
    pthread_mutex_unlock(&h->lock);
}

int hls_read(Hls *h, u8 *buf, int n)
{
    if (n <= 0)
        return 0;
    pthread_mutex_lock(&h->lock);
    int result;
    for (;;) {
        if (h->stop || h->interrupt) {
            result = HLS_INTERRUPTED;
            break;
        }
        if (h->fill) {
            result = (int)MIN((size_t)n, MIN(h->fill, HLS_FIFO - h->head));
            memcpy(buf, h->fifo + h->head, (size_t)result);
            h->head = (h->head + (size_t)result) % HLS_FIFO;
            h->fill -= (size_t)result;
            pthread_cond_signal(&h->work);
            break;
        }
        if (h->run_end) {
            result = HLS_RUN_END;
            break;
        }
        if (h->gave_up) {
            result = h->dead ? HLS_LINKS : HLS_FAILED;
            break;
        }
        pthread_cond_wait(&h->data, &h->lock);
    }
    pthread_mutex_unlock(&h->lock);
    return result;
}

bool hls_next_run(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    bool more = h->run_end && !h->over;
    if (more) {
        h->run_open = h->run_end = false;
        h->fill = 0;
        pthread_cond_broadcast(&h->work);
    }
    pthread_mutex_unlock(&h->lock);
    return more;
}

void hls_run(Hls *h, i64 *start_us, i64 *disc)
{
    pthread_mutex_lock(&h->lock);
    *start_us = h->run_start_us;
    *disc = h->run_disc;
    pthread_mutex_unlock(&h->lock);
}

void hls_interrupt(Hls *h, bool on)
{
    pthread_mutex_lock(&h->lock);
    h->interrupt = on;
    pthread_cond_broadcast(&h->data);
    pthread_mutex_unlock(&h->lock);
}

HlsInfo hls_info(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    const HlsList *l = &h->list;
    HlsInfo i = {.live = h->ready && !l->ended, .needs_refresh = h->dead, .speed = h->speed,
                 .duration_us = l->ended ? l->total_us : 0, .window_start_us = l->n_seg ? l->seg[0].start_us : 0};
    pthread_mutex_unlock(&h->lock);
    return i;
}

void hls_stop(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    h->stop = true;
    atomic_store(&h->cancel.stop, true);
    pthread_cond_broadcast(&h->work);
    pthread_cond_broadcast(&h->data);
    pthread_mutex_unlock(&h->lock);
}

void hls_free(Hls *h)
{
    if (!h)
        return;
    hls_stop(h);
    thread_join(&h->thread);
    pthread_cond_destroy(&h->work);
    pthread_cond_destroy(&h->data);
    pthread_mutex_destroy(&h->lock);
    arena_free(&h->arena);
    av_free(h->aes);
    free(h->fifo);
    free(h->run_map_url);
    free(h->key_url);
    free(h->job_headers);
    free(h->url);
    free(h->headers);
    free(h);
}
