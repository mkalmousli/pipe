#include "demux_int.h"

#include <stdio.h>

static const i64 READ_AHEAD_US = 40 * 1000000;

void info_copy(StreamInfo *to, const StreamInfo *from)
{
    *to = *from;
    to->id = xstrdup(from->id ? from->id : "");
    to->url = xstrdup(from->url ? from->url : "");
    to->headers = xstrdup(from->headers ? from->headers : "");
    to->audio_group = xstrdup(from->audio_group ? from->audio_group : "");
}

void info_free(StreamInfo *s)
{
    free(s->id);
    free(s->url);
    free(s->headers);
    free(s->audio_group);
    *s = (StreamInfo){0};
}

void codec_unref(Codec *c)
{
    if (c && atomic_fetch_sub(&c->refs, 1) == 1) {
        avcodec_parameters_free(&c->par);
        free(c);
    }
}

void packet_drop(Packet *p)
{
    av_packet_free(&p->pkt);
    codec_unref(p->codec);
    *p = (Packet){0};
}

static void queue_clear(Queue *q)
{
    for (; q->n; q->n--, q->head = (q->head + 1) % q->cap)
        packet_drop(&q->p[q->head]);
    q->bytes = 0;
    q->end = INT64_MIN;
    q->eof = false;
}

static void queue_push(Queue *q, Packet p)
{
    if (q->n == q->cap) {
        int cap = MAX(64, q->cap * 2);
        Packet *more = NEW_N(Packet, cap);
        for (int i = 0; i < q->n; i++)
            more[i] = q->p[(q->head + i) % q->cap];
        free(q->p);
        q->p = more;
        q->cap = cap;
        q->head = 0;
    }
    q->p[(q->head + q->n++) % q->cap] = p;
    q->bytes += (size_t)p.pkt->size;
    q->end = MAX(q->end, p.pts + p.dur);
}

static Packet queue_pop(Queue *q)
{
    Packet p = q->p[q->head];
    q->head = (q->head + 1) % q->cap;
    q->n--;
    q->bytes -= (size_t)p.pkt->size;
    return p;
}

// Enough of every track. One that has nothing yet may push the other past the size limit, but not for ever.
static bool full(const Demux *d)
{
    size_t bytes = 0;
    bool enough = true, starving = false;
    for (int t = 0; t < TRACKS; t++) {
        const Queue *q = &d->q[t];
        if (!d->has[t] || !q->want)
            continue;
        bytes += q->bytes;
        starving |= !q->n;
        enough &= q->n && q->end - q->p[q->head].pts >= READ_AHEAD_US;
    }
    return enough || bytes > (starving ? 2 * d->max_bytes : d->max_bytes);
}

static void fail(Demux *d, int e)
{
    char why[96] = "";
    av_strerror(e, why, sizeof why);
    pthread_mutex_lock(&d->lock);
    d->failed = true;
    if (d->last_error == RANGE_LINKS)
        scopy(d->error, sizeof d->error, "The links to this video stopped working");
    else if (d->last_error == RANGE_NETWORK)
        scopy(d->error, sizeof d->error, "No connection to the video server");
    else
        snprintf(d->error, sizeof d->error, "This video cannot be read: %s", why);
    pthread_cond_broadcast(&d->data);
    pthread_mutex_unlock(&d->lock);
    LOGW("media: %s", d->error);
}

static bool pending(Demux *d)
{
    pthread_mutex_lock(&d->lock);
    bool p = d->stop || d->want_gen != d->gen;
    pthread_mutex_unlock(&d->lock);
    return p;
}

static void notify(Demux *d) { d->cfg.wake(d->cfg.ctx); }

static void store(Demux *d, AVPacket *pkt)
{
    int t = pkt->stream_index == d->index[TRACK_VIDEO] ? TRACK_VIDEO : pkt->stream_index == d->index[TRACK_AUDIO] ? TRACK_AUDIO : -1;
    i64 ts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
    if (t < 0 || !pkt->size) {
        av_packet_free(&pkt);
        return;
    }
    AVRational tb = d->fmt->streams[pkt->stream_index]->time_base;
    if (ts != AV_NOPTS_VALUE) {
        ts = av_rescale_q(ts, tb, AV_TIME_BASE_Q);
        if (!d->offset_known)
            demux_map_time(d, ts);
        ts -= d->offset;
    }
    Packet p = {.pkt = pkt, .codec = d->codec[t], .pts = ts, .key = (pkt->flags & AV_PKT_FLAG_KEY) != 0};
    p.dur = pkt->duration > 0 ? av_rescale_q(pkt->duration, tb, AV_TIME_BASE_Q) : 0;
    pthread_mutex_lock(&d->lock);
    Queue *q = &d->q[t];
    bool wanted = q->want && d->gen == d->want_gen;
    if (wanted) {
        if (ts == AV_NOPTS_VALUE || ts < INT64_MIN / 4 || ts > INT64_MAX / 4)
            p.pts = q->end == INT64_MIN ? d->want_us : q->end;    // raw streams and broken files
        p.dts = pkt->dts != AV_NOPTS_VALUE ? av_rescale_q(pkt->dts, tb, AV_TIME_BASE_Q) - d->offset : p.pts;
        p.dur = CLAMP(p.dur, 0, 10000000);
        pkt->pts = p.pts;
        pkt->dts = p.dts;
        pkt->duration = p.dur;
        atomic_fetch_add(&p.codec->refs, 1);
        bool first = !q->n;
        queue_push(q, p);
        pthread_cond_broadcast(&d->data);
        pthread_mutex_unlock(&d->lock);
        if (first)
            notify(d);
        return;
    }
    pthread_mutex_unlock(&d->lock);
    av_packet_free(&pkt);
}

static void publish(Demux *d)
{
    i64 dur = d->hls ? hls_info(d->hls).duration_us : d->fmt->duration > 0 ? d->fmt->duration : 0;
    pthread_mutex_lock(&d->lock);
    d->open = true;
    d->duration = dur;
    for (int t = 0; t < TRACKS; t++)
        d->has[t] = d->codec[t] != NULL;
    pthread_cond_broadcast(&d->data);
    pthread_mutex_unlock(&d->lock);
    notify(d);
}

static void set_eof(Demux *d)
{
    pthread_mutex_lock(&d->lock);
    if (d->gen == d->want_gen)
        for (int t = 0; t < TRACKS; t++)
            d->q[t].eof = true;
    pthread_cond_broadcast(&d->data);
    while (!d->stop && d->gen == d->want_gen)
        pthread_cond_wait(&d->space, &d->lock);
    pthread_mutex_unlock(&d->lock);
}

// Takes over the newest seek. Interrupts stay on until here, so an old read cannot hold it up.
static i64 accept_seek(Demux *d)
{
    pthread_mutex_lock(&d->lock);
    d->gen = d->want_gen;
    i64 us = d->want_us;
    if (!d->stop) {
        if (d->range)
            range_interrupt(d->range, false);
        else
            hls_interrupt(d->hls, false);
    }
    pthread_mutex_unlock(&d->lock);
    return us;
}

// Opens the container (again), at the position asked for. Returns an AVERROR.
static int start(Demux *d, bool *opened)
{
    i64 us = accept_seek(d);
    int e;
    if (d->hls) {
        if (!hls_ready(d->hls)) {
            d->last_error = hls_info(d->hls).needs_refresh ? HLS_LINKS : pending(d) ? HLS_INTERRUPTED : HLS_FAILED;
            return d->last_error == HLS_INTERRUPTED ? AVERROR_EXIT : AVERROR(EIO);
        }
        // In a live stream the lists of the renditions may be shifted against each other by a segment.
        bool live = hls_info(d->hls).live;
        hls_seek(d->hls, live && us > 0 ? MAX(us - 5000000, 0) : us);
        e = demux_open_format(d);
    } else {
        e = *opened ? 0 : demux_open_format(d);
        if (e >= 0 && (*opened || us > 0))
            e = demux_seek_format(d, us);
        bool usable = d->fmt && (d->codec[TRACK_VIDEO] || d->codec[TRACK_AUDIO]);
        if (e < 0 && e != AVERROR_EXIT && usable && !d->last_error)
            e = 0;                        // no way to jump in this file: go on where we are
    }
    if (e >= 0 && (!*opened || d->hls)) {
        *opened = true;
        publish(d);
    }
    return e;
}

static void *demux_main(void *arg)
{
    Demux *d = arg;
    bool opened = false, begin = true;
    int bad = 0;
    for (;;) {
        pthread_mutex_lock(&d->lock);
        while (!d->stop && !begin && d->gen == d->want_gen && full(d))
            pthread_cond_wait(&d->space, &d->lock);
        bool stop = d->stop;
        begin |= d->gen != d->want_gen;
        pthread_mutex_unlock(&d->lock);
        if (stop)
            break;
        if (begin) {
            int e = start(d, &opened);
            begin = e == AVERROR_EXIT;
            bad = 0;
            if (e < 0 && e != AVERROR_EXIT) {
                u8 head[7];
                if (d->range && !opened && range_read(d->range, 0, head, 7) == 7 && !memcmp(head, "#EXTM3U", 7)) {
                    pthread_mutex_lock(&d->lock);
                    d->master = true;
                    pthread_mutex_unlock(&d->lock);
                }
                fail(d, e);
                break;
            }
            continue;
        }
        AVPacket *pkt = av_packet_alloc();
        int e = pkt ? av_read_frame(d->fmt, pkt) : AVERROR(ENOMEM);
        if (e >= 0) {
            bad = 0;
            store(d, pkt);
            continue;
        }
        av_packet_free(&pkt);
        if (d->last_error == RANGE_INTERRUPTED && pending(d))
            continue;
        if (d->last_error < RANGE_INTERRUPTED) {
            fail(d, e);
            break;
        }
        if (d->hls && (e == AVERROR_EOF || ++bad > 100) && hls_next_run(d->hls)) {
            e = demux_open_format(d);
            if (e < 0 && !d->fmt && d->last_error != RANGE_INTERRUPTED) {
                fail(d, e);
                break;
            }
            begin = e < 0 && pending(d);
            if (e >= 0)
                publish(d);
            continue;
        }
        if (e == AVERROR_EOF || !d->fmt || bad > 100) {
            bad = 0;
            set_eof(d);
            notify(d);
        } else if (e != AVERROR(EAGAIN) && !d->hls) {
            bad++;                        // damaged data: the demuxer looks for the next good place
        }
    }
    notify(d);
    return NULL;
}

Demux *demux_open(const DemuxConfig *c)
{
    Demux *d = NEW(Demux);
    atomic_store(&d->refs, 1);
    d->cfg = *c;
    info_copy(&d->info, c->info);
    d->cfg.info = &d->info;
    d->want_us = c->start_us;
    d->want_gen = c->gen;
    d->gen = c->gen;
    d->max_bytes = (c->video ? sizeof(void *) == 4 ? 24 : 48 : 6) * (size_t)1024 * 1024;
    for (int t = 0; t < TRACKS; t++) {
        d->index[t] = -1;
        d->q[t].end = INT64_MIN;
        d->q[t].want = t == TRACK_VIDEO ? c->video : c->audio;
    }
    pthread_mutex_init(&d->lock, NULL);
    cond_init(&d->space);
    cond_init(&d->data);
    if (d->info.hls)
        d->hls = hls_open(c->http, d->info.url, d->info.headers);
    else
        d->range = range_open(c->http, d->info.url, d->info.headers, (c->video ? 16 : 4) * (size_t)1024 * 1024);
    if (!thread_start(&d->thread, "pipe-demux", demux_main, d)) {
        d->failed = true;
        scopy(d->error, sizeof d->error, "Out of threads");
    }
    return d;
}

Demux *demux_ref(Demux *d)
{
    atomic_fetch_add(&d->refs, 1);
    return d;
}

void demux_stop(Demux *d)
{
    pthread_mutex_lock(&d->lock);
    d->stop = true;
    if (d->range)
        range_stop(d->range);
    else
        hls_stop(d->hls);
    pthread_cond_broadcast(&d->space);
    pthread_cond_broadcast(&d->data);
    pthread_mutex_unlock(&d->lock);
}

void demux_unref(Demux *d)
{
    if (!d || atomic_fetch_sub(&d->refs, 1) != 1)
        return;
    demux_stop(d);
    thread_join(&d->thread);
    demux_close_format(d);
    range_free(d->range);
    hls_free(d->hls);
    for (int t = 0; t < TRACKS; t++) {
        queue_clear(&d->q[t]);
        free(d->q[t].p);
    }
    pthread_cond_destroy(&d->space);
    pthread_cond_destroy(&d->data);
    pthread_mutex_destroy(&d->lock);
    info_free(&d->info);
    free(d);
}

void demux_seek(Demux *d, i64 us, u32 gen)
{
    pthread_mutex_lock(&d->lock);
    d->want_us = us;
    d->want_gen = gen;
    for (int t = 0; t < TRACKS; t++)
        queue_clear(&d->q[t]);
    if (d->range)
        range_interrupt(d->range, true);
    else
        hls_interrupt(d->hls, true);
    pthread_cond_broadcast(&d->space);
    pthread_cond_broadcast(&d->data);
    pthread_mutex_unlock(&d->lock);
}

void demux_set_url(Demux *d, const StreamInfo *s)
{
    if (d->range)
        range_set_url(d->range, s->url, s->headers);
    else
        hls_set_url(d->hls, s->url, s->headers);
}

void demux_want(Demux *d, Track t, bool on)
{
    pthread_mutex_lock(&d->lock);
    d->q[t].want = on;
    if (!on)
        queue_clear(&d->q[t]);
    pthread_cond_broadcast(&d->space);
    pthread_mutex_unlock(&d->lock);
}

void demux_kick(Demux *d)
{
    pthread_mutex_lock(&d->lock);
    pthread_cond_broadcast(&d->data);
    pthread_mutex_unlock(&d->lock);
}

int demux_get(Demux *d, Track t, u32 gen, u64 wait_ns, Packet *out)
{
    int result = 0;
    pthread_mutex_lock(&d->lock);
    Queue *q = &d->q[t];
    for (int turn = 0; turn < 2 && !result; turn++) {
        if (gen != d->want_gen)
            break;
        if (q->n) {
            *out = queue_pop(q);
            result = 1;
            pthread_cond_signal(&d->space);
        } else if (q->eof || d->failed || d->stop || (d->open && !d->has[t])) {
            result = -1;
        } else if (!turn && wait_ns) {
            cond_wait_ns(&d->data, &d->lock, wait_ns);
        }
    }
    pthread_mutex_unlock(&d->lock);
    return result;
}

bool demux_skip_to_key(Demux *d, Track t, i64 us)
{
    pthread_mutex_lock(&d->lock);
    Queue *q = &d->q[t];
    int skip = 0;
    for (int i = 0; i < q->n; i++) {
        const Packet *p = &q->p[(q->head + i) % q->cap];
        if (p->pts > us + 1000000)
            break;
        if (p->key && p->pts <= us)
            skip = i;
    }
    for (int i = 0; i < skip; i++) {
        Packet p = queue_pop(q);
        packet_drop(&p);
    }
    pthread_cond_signal(&d->space);
    pthread_mutex_unlock(&d->lock);
    return skip > 0;
}

DemuxInfo demux_info(Demux *d)
{
    DemuxInfo i = {0};
    HlsInfo h = {0};
    RangeInfo r = {0};
    if (d->hls)
        h = hls_info(d->hls);
    else
        r = range_info(d->range);
    pthread_mutex_lock(&d->lock);
    i.open = d->open;
    i.failed = d->failed;
    i.is_hls_master = d->master;
    i.live = h.live;
    i.needs_refresh = h.needs_refresh || r.needs_refresh;
    i.duration_us = h.duration_us ? h.duration_us : d->duration;
    i.window_us = h.window_start_us;
    i.speed = d->hls ? h.speed : r.speed;
    i.full = d->open && full(d);
    for (int t = 0; t < TRACKS; t++) {
        i.has[t] = d->has[t];
        i.eof[t] = d->q[t].eof;
        i.end_us[t] = d->q[t].end;
        i.queued[t] = d->q[t].n;
    }
    scopy(i.error, sizeof i.error, d->error);
    pthread_mutex_unlock(&d->lock);
    return i;
}

const StreamInfo *demux_stream(const Demux *d) { return &d->info; }
