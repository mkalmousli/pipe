#include "video.h"

#include <stdlib.h>

enum { QUEUE = 4 };
static const i64 LATE_US = 25000, VERY_LATE_US = 400000;

struct Video {
    VideoConfig cfg;
    Thread thread;
    pthread_mutex_t lock;
    pthread_cond_t space;
    bool stop;
    VFrame q[QUEUE];
    int head, n;
    u32 gen, seen_gen;
    i64 seek_us;
    bool shown;                      // something of this generation was put into the queue
    bool drained;                    // the decoder gave out everything
    VideoInfo info;

    // Thread only:
    VDec *dec;
    Codec *codec;
    VFrame spare;                    // last picture before the target, for seeks behind the last picture
    u64 last_put;
    int errors;
};

static bool outdated(Video *v)
{
    pthread_mutex_lock(&v->lock);
    bool o = v->stop || v->gen != v->seen_gen;
    pthread_mutex_unlock(&v->lock);
    return o;
}

static void clear(Video *v)
{
    for (; v->n; v->n--, v->head = (v->head + 1) % QUEUE)
        vframe_drop(&v->q[v->head]);
}

static void put(Video *v, VFrame *f)
{
    pthread_mutex_lock(&v->lock);
    while (v->n == QUEUE && !v->stop && v->gen == v->seen_gen)
        pthread_cond_wait(&v->space, &v->lock);
    bool good = !v->stop && v->gen == v->seen_gen, first = good && !v->n;
    if (good) {
        v->q[(v->head + v->n++) % QUEUE] = *f;
        if (!v->shown)
            v->info.first_us = f->pts;
        v->shown = true;
        v->info.end_us = f->pts + f->dur;
        v->info.width = f->width;
        v->info.height = f->height;
        *f = (VFrame){0};
    }
    pthread_mutex_unlock(&v->lock);
    vframe_drop(f);
    v->last_put = now_ns();
    if (first)
        v->cfg.wake(v->cfg.ctx);
}

static void count_late(Video *v)
{
    pthread_mutex_lock(&v->lock);
    v->info.late++;
    pthread_mutex_unlock(&v->lock);
}

// Decides what happens to a new picture: before the target, too late, or shown.
static void handle(Video *v, VFrame *f)
{
    pthread_mutex_lock(&v->lock);
    i64 target = v->seek_us, end = v->info.end_us;
    bool shown = v->shown;
    v->info.decoded++;
    v->info.hardware = v->dec->hardware;
    int fps = v->info.fps;
    pthread_mutex_unlock(&v->lock);
    if (f->dur <= 0)
        f->dur = 1000000 / (fps > 0 ? fps : 25);
    if (f->pts == AV_NOPTS_VALUE)
        f->pts = end != INT64_MIN ? end : MAX(target, 0);
    // Containers with millisecond times are off by half of one, hence the tolerance.
    if (target >= 0 && !shown && f->pts + f->dur <= target + MIN(1000, f->dur / 4)) {
        vframe_drop(&v->spare);
        v->spare = *f;
        *f = (VFrame){0};
        return;
    }
    vframe_drop(&v->spare);
    i64 clock = v->cfg.clock(v->cfg.ctx);
    // Even a machine that is too slow shows a picture five times a second.
    if (shown && clock >= 0 && f->pts + f->dur < clock - LATE_US && now_ns() - v->last_put < 200000000) {
        count_late(v);
        vframe_drop(f);
        return;
    }
    put(v, f);
}

static bool same_parameters(const Codec *a, const Codec *b)
{
    const AVCodecParameters *p = a->par, *q = b->par;
    return p->codec_id == q->codec_id && p->width == q->width && p->height == q->height &&
           p->extradata_size == q->extradata_size &&
           (!p->extradata_size || !memcmp(p->extradata, q->extradata, (size_t)p->extradata_size));
}

// Gives out what is finished. False: a seek or the end came.
static bool fetch(Video *v)
{
    VFrame f = {0};
    while (v->dec && v->dec->receive(v->dec, &f) >= 0) {
        handle(v, &f);
        if (outdated(v))
            return false;
    }
    return !outdated(v);
}

static bool prepare(Video *v, Codec *c)
{
    if (c == v->codec)
        return v->dec != NULL;
    bool keep = v->codec && v->dec && same_parameters(v->codec, c);
    if (!keep && v->dec) {
        v->dec->send(v->dec, NULL);
        fetch(v);
        v->dec->close(v->dec);
        v->dec = NULL;
    }
    codec_unref(v->codec);
    atomic_fetch_add(&c->refs, 1);
    v->codec = c;
    if (!keep)
        v->dec = vdec_open(c, v->cfg.allow_hardware);
    pthread_mutex_lock(&v->lock);
    v->info.failed = !v->dec;
    v->info.fps = c->fps ? c->fps : v->info.fps;
    v->info.hardware = v->dec && v->dec->hardware;
    scopy(v->info.codec, sizeof v->info.codec, avcodec_get_name(c->par->codec_id));
    pthread_mutex_unlock(&v->lock);
    if (!v->dec)
        v->cfg.wake(v->cfg.ctx);
    return v->dec != NULL;
}

static void decode(Video *v, Packet *p)
{
    if (!prepare(v, p->codec))
        return;
    pthread_mutex_lock(&v->lock);
    i64 target = v->shown ? INT64_MIN : v->seek_us;
    bool behind = v->shown;
    pthread_mutex_unlock(&v->lock);
    i64 clock = v->cfg.clock(v->cfg.ctx);
    behind = behind && clock >= 0 && p->pts + p->dur < clock - LATE_US;
    // On the way to the target, or when late, nobody misses the pictures that no other one needs.
    v->dec->skip_unused(v->dec, behind || p->pts + p->dur < target);
    for (int tries = 0; tries < 100; tries++) {
        int e = v->dec->send(v->dec, p->pkt);
        if (e == AVERROR(EAGAIN)) {
            if (!fetch(v))
                return;
            sleep_ns(tries ? 1000000 : 0);
            continue;
        }
        v->errors = e < 0 ? v->errors + 1 : 0;
        break;
    }
    if (v->errors > 60) {                     // e.g. a hardware decoder that gave up
        pthread_mutex_lock(&v->lock);
        v->info.failed = true;
        pthread_mutex_unlock(&v->lock);
        v->cfg.wake(v->cfg.ctx);
        v->errors = 0;
    }
    fetch(v);
    if (behind && clock - p->pts > VERY_LATE_US && !outdated(v) &&
        demux_skip_to_key(v->cfg.demux, TRACK_VIDEO, clock)) {
        v->dec->flush(v->dec);
        count_late(v);
    }
}

static void finish(Video *v)
{
    if (v->dec) {
        v->dec->send(v->dec, NULL);
        if (!fetch(v))
            return;
        v->dec->flush(v->dec);
    }
    if (!vframe_empty(&v->spare))
        put(v, &v->spare);
    pthread_mutex_lock(&v->lock);
    v->drained = true;
    pthread_mutex_unlock(&v->lock);
    v->cfg.wake(v->cfg.ctx);
}

static void *video_main(void *arg)
{
    Video *v = arg;
    for (;;) {
        pthread_mutex_lock(&v->lock);
        while (!v->stop && v->drained && v->gen == v->seen_gen)
            pthread_cond_wait(&v->space, &v->lock);
        bool stop = v->stop, fresh = v->gen != v->seen_gen;
        if (fresh) {
            v->seen_gen = v->gen;
            clear(v);
            v->shown = v->drained = false;
            v->info.end_us = v->info.first_us = INT64_MIN;
        }
        u32 gen = v->gen;
        pthread_mutex_unlock(&v->lock);
        if (stop)
            break;
        if (fresh) {
            vframe_drop(&v->spare);
            if (v->dec)
                v->dec->flush(v->dec);
        }
        Packet p;
        int got = demux_get(v->cfg.demux, TRACK_VIDEO, gen, 0, &p);
        if (!got) {
            pthread_mutex_lock(&v->lock);
            v->info.starving = !v->n;
            pthread_mutex_unlock(&v->lock);
            // Hardware decoders finish pictures on their own, so keep asking.
            got = demux_get(v->cfg.demux, TRACK_VIDEO, gen, v->dec && v->dec->hardware ? 5000000 : 50000000, &p);
        }
        if (got > 0) {
            pthread_mutex_lock(&v->lock);
            v->info.starving = false;
            pthread_mutex_unlock(&v->lock);
            decode(v, &p);
            packet_drop(&p);
        } else if (got < 0) {
            finish(v);
        } else {
            fetch(v);
        }
    }
    vframe_drop(&v->spare);
    if (v->dec)
        v->dec->close(v->dec);
    codec_unref(v->codec);
    return NULL;
}

Video *video_new(const VideoConfig *c)
{
    Video *v = NEW(Video);
    v->cfg = *c;
    demux_ref(c->demux);
    v->gen = c->gen;
    v->seen_gen = c->gen - 1;
    v->seek_us = c->start_us;
    v->info.end_us = v->info.first_us = INT64_MIN;
    v->info.fps = demux_stream(c->demux)->fps;
    pthread_mutex_init(&v->lock, NULL);
    cond_init(&v->space);
    if (!thread_start(&v->thread, "pipe-video", video_main, v))
        v->info.failed = true;
    return v;
}

void video_stop(Video *v)
{
    pthread_mutex_lock(&v->lock);
    v->stop = true;
    pthread_cond_broadcast(&v->space);
    pthread_mutex_unlock(&v->lock);
    demux_kick(v->cfg.demux);
}

void video_free(Video *v)
{
    if (!v)
        return;
    video_stop(v);
    thread_join(&v->thread);
    clear(v);
    demux_unref(v->cfg.demux);
    pthread_cond_destroy(&v->space);
    pthread_mutex_destroy(&v->lock);
    free(v);
}

void video_seek(Video *v, i64 us, u32 gen)
{
    pthread_mutex_lock(&v->lock);
    v->seek_us = us;
    v->gen = gen;
    v->shown = v->drained = v->info.starving = false;
    v->info.end_us = v->info.first_us = INT64_MIN;
    clear(v);
    pthread_cond_broadcast(&v->space);
    pthread_mutex_unlock(&v->lock);
}

bool video_take(Video *v, i64 us, VFrame *out, int *skipped)
{
    bool got = false;
    pthread_mutex_lock(&v->lock);
    while (v->n) {
        VFrame *f = &v->q[v->head];
        bool first = f->pts == v->info.first_us;
        if (!first && f->pts > us)
            break;
        if (got) {
            vframe_drop(out);
            (*skipped)++;
        }
        *out = *f;
        *f = (VFrame){0};
        v->head = (v->head + 1) % QUEUE;
        v->n--;
        got = true;
        if (first && us < out->pts)
            break;
    }
    if (got)
        pthread_cond_signal(&v->space);
    pthread_mutex_unlock(&v->lock);
    return got;
}

bool video_covers(Video *v, i64 us)
{
    pthread_mutex_lock(&v->lock);
    bool c = v->n && v->q[v->head].pts <= us;
    pthread_mutex_unlock(&v->lock);
    return c;
}

VideoInfo video_info(Video *v)
{
    pthread_mutex_lock(&v->lock);
    VideoInfo i = v->info;
    i.ready = v->shown;
    i.ended = v->drained;
    i.starving = i.starving && !v->n && !v->drained;
    pthread_mutex_unlock(&v->lock);
    return i;
}

Demux *video_demux(Video *v) { return v->cfg.demux; }
