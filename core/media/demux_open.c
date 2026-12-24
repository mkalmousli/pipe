// Containers over our own IO. FFmpeg never opens anything itself.
#include "demux_int.h"

enum { IO_BUFFER = 64 * 1024 };

static int io_error(int reason)
{
    // RANGE_* and HLS_* share their numbers.
    return reason == 0 ? AVERROR_EOF : reason == RANGE_INTERRUPTED ? AVERROR_EXIT : AVERROR(EIO);
}

static int read_range(void *ctx, uint8_t *buf, int n)
{
    Demux *d = ctx;
    int got = range_read(d->range, d->pos, buf, n);
    d->last_error = MIN(got, 0);
    if (got <= 0)
        return io_error(got);
    d->pos += got;
    return got;
}

static int64_t seek_range(void *ctx, int64_t offset, int whence)
{
    Demux *d = ctx;
    i64 size = whence == SEEK_SET || whence == SEEK_CUR ? 0 : range_size(d->range);
    if (whence & AVSEEK_SIZE)
        return size >= 0 ? size : AVERROR(ENOSYS);
    i64 base = whence == SEEK_CUR ? d->pos : whence == SEEK_END ? size : 0;
    if (base < 0 || offset < -base || offset > INT64_MAX - base)
        return AVERROR(EINVAL);
    return d->pos = base + offset;
}

static int read_hls(void *ctx, uint8_t *buf, int n)
{
    Demux *d = ctx;
    int got = hls_read(d->hls, buf, n);
    d->last_error = MIN(got, 0);
    return got > 0 ? got : io_error(got);
}

static int refuse_open(AVFormatContext *s, AVIOContext **pb, const char *url, int flags, AVDictionary **options)
{
    (void)s, (void)pb, (void)url, (void)flags, (void)options;
    return AVERROR(EACCES);           // references inside a file to other files
}

void demux_close_format(Demux *d)
{
    avformat_close_input(&d->fmt);
    if (d->io) {
        av_freep(&d->io->buffer);
        avio_context_free(&d->io);
    }
    for (int t = 0; t < TRACKS; t++) {
        codec_unref(d->codec[t]);
        d->codec[t] = NULL;
        d->index[t] = -1;
    }
}

static bool complete(const AVFormatContext *f)
{
    if (!f->nb_streams || (f->ctx_flags & AVFMTCTX_NOHEADER))
        return false;
    for (unsigned i = 0; i < f->nb_streams; i++) {
        const AVCodecParameters *p = f->streams[i]->codecpar;
        if (p->codec_type == AVMEDIA_TYPE_VIDEO && (!p->codec_id || !p->width || !p->height))
            return false;
        if (p->codec_type == AVMEDIA_TYPE_AUDIO && (!p->codec_id || !p->sample_rate || !p->ch_layout.nb_channels))
            return false;
    }
    return true;
}

static void choose(Demux *d, Track t, enum AVMediaType type, int other)
{
    int i = av_find_best_stream(d->fmt, type, -1, other, NULL, 0);
    if (i < 0 || (d->fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        return;
    AVStream *s = d->fmt->streams[i];
    Codec *c = NEW(Codec);
    atomic_store(&c->refs, 1);
    c->par = avcodec_parameters_alloc();
    if (!c->par || avcodec_parameters_copy(c->par, s->codecpar) < 0) {
        codec_unref(c);
        return;
    }
    c->time_base = s->time_base;
    AVRational r = s->avg_frame_rate.num > 0 && s->avg_frame_rate.den > 0 ? s->avg_frame_rate : s->r_frame_rate;
    c->fps = r.num > 0 && r.den > 0 ? (int)CLAMP(av_q2d(r) + 0.5, 0, 1000) : 0;
    s->discard = AVDISCARD_DEFAULT;
    d->index[t] = i;
    d->codec[t] = c;
}

int demux_open_format(Demux *d)
{
    demux_close_format(d);
    d->pos = 0;
    u8 *buffer = av_malloc(IO_BUFFER);
    if (!buffer)
        return AVERROR(ENOMEM);
    d->io = avio_alloc_context(buffer, IO_BUFFER, 0, d, d->hls ? read_hls : read_range, NULL, d->hls ? NULL : seek_range);
    if (!d->io) {
        av_free(buffer);
        return AVERROR(ENOMEM);
    }
    d->io->seekable = d->hls ? 0 : AVIO_SEEKABLE_NORMAL;
    if (!(d->fmt = avformat_alloc_context()))
        return AVERROR(ENOMEM);
    d->fmt->pb = d->io;
    d->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    d->fmt->io_open = refuse_open;
    d->fmt->probesize = 2 * 1024 * 1024;
    d->fmt->max_analyze_duration = AV_TIME_BASE;
    int e = avformat_open_input(&d->fmt, "", NULL, NULL);     // frees fmt on failure
    if (e < 0)
        return d->last_error ? io_error(d->last_error) : e;
    if (!complete(d->fmt) && (e = avformat_find_stream_info(d->fmt, NULL)) < 0)
        return d->last_error ? io_error(d->last_error) : e;
    for (unsigned i = 0; i < d->fmt->nb_streams; i++)
        d->fmt->streams[i]->discard = AVDISCARD_ALL;
    if (d->cfg.video)
        choose(d, TRACK_VIDEO, AVMEDIA_TYPE_VIDEO, -1);
    if (d->cfg.audio)
        choose(d, TRACK_AUDIO, AVMEDIA_TYPE_AUDIO, d->index[TRACK_VIDEO]);
    if (d->index[TRACK_VIDEO] < 0 && d->index[TRACK_AUDIO] < 0)
        return AVERROR_STREAM_NOT_FOUND;
    if (d->hls) {
        d->offset_known = false;
    } else {
        d->offset = d->cfg.alone && d->fmt->start_time != AV_NOPTS_VALUE ? d->fmt->start_time : 0;
        d->offset_known = true;
    }
    return 0;
}

int demux_seek_format(Demux *d, i64 us)
{
    d->io->eof_reached = 0;
    d->io->error = 0;
    d->last_error = 0;
    int i = d->index[TRACK_VIDEO] >= 0 ? d->index[TRACK_VIDEO] : d->index[TRACK_AUDIO];
    const AVStream *s = d->fmt->streams[i];
    if (d->index[TRACK_VIDEO] < 0)
        us -= 100000;                     // sound decoders need a few packets to settle; the player cuts them off
    i64 at = av_rescale_q(MAX(us, 0) + d->offset, AV_TIME_BASE_Q, s->time_base);
    int e = av_seek_frame(d->fmt, i, at, AVSEEK_FLAG_BACKWARD);
    if (e < 0 && d->last_error != RANGE_INTERRUPTED)     // before the first keyframe, or no index
        e = avformat_seek_file(d->fmt, i, INT64_MIN, at, INT64_MAX, 0);
    return d->last_error == RANGE_INTERRUPTED ? AVERROR_EXIT : e;
}

void demux_map_time(Demux *d, i64 ts)
{
    i64 start, disc;
    hls_run(d->hls, &start, &disc);
    TimeMap *m = d->cfg.times;
    int slot = (int)(((disc % TIME_MAP) + TIME_MAP) % TIME_MAP);
    pthread_mutex_lock(&m->lock);
    // Renditions may cut their segments at different places. More than 10 s apart is something else: the 33-bit
    // timestamps of TS started over, or the sender did.
    bool fits = m->e[slot].set && m->e[slot].disc == disc && llabs(ts - m->e[slot].offset - start) < 10000000;
    if (!fits) {
        m->e[slot].set = true;
        m->e[slot].disc = disc;
        m->e[slot].offset = ts - start;
    }
    d->offset = m->e[slot].offset;
    pthread_mutex_unlock(&m->lock);
    d->offset_known = true;
}
