#include "sound_int.h"

#include <libavutil/opt.h>

enum { PIECE = 2048 };
static const double GAP_US = 30000;      // smaller jumps of the timestamps are rounding, not silence

static void close_decoder(Sound *s)
{
    avcodec_free_context(&s->dec);
    swr_free(&s->swr);
    codec_unref(s->codec);
    s->codec = NULL;
}

// Takes over the reference to c.
static bool open_decoder(Sound *s, Codec *c)
{
    if (s->codec && s->dec && s->codec->par->codec_id == c->par->codec_id &&
        s->codec->par->extradata_size == c->par->extradata_size &&
        !memcmp(s->codec->par->extradata ? s->codec->par->extradata : (u8 *)"",
                c->par->extradata ? c->par->extradata : (u8 *)"", (size_t)c->par->extradata_size)) {
        codec_unref(s->codec);
        s->codec = c;
        avcodec_flush_buffers(s->dec);
        return true;
    }
    close_decoder(s);
    s->codec = c;
    const AVCodec *codec = avcodec_find_decoder(c->par->codec_id);
    s->dec = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!s->dec || avcodec_parameters_to_context(s->dec, c->par) < 0)
        return false;
    s->dec->pkt_timebase = AV_TIME_BASE_Q;
    s->dec->thread_count = 1;
    if (avcodec_open2(s->dec, codec, NULL) < 0) {
        avcodec_free_context(&s->dec);
        return false;
    }
    pthread_mutex_lock(&s->lock);
    scopy(s->codec_name, sizeof s->codec_name, avcodec_get_name(c->par->codec_id));
    pthread_mutex_unlock(&s->lock);
    return true;
}

static bool outdated(Sound *s) { return s->stop || s->gen != s->seen_gen || s->source_gen != s->current_gen; }

// Frames to have before the start: the first gulp of a device, on phones 120 ms and more. Not above what play() fills up to.
static int enough(int rate) { return MIN(rate / 4, RING_FRAMES / 2); }

// Through the tempo changer into the ring; waits for space. False if a seek or the end came.
static bool play(Sound *s, const float *p, int frames)
{
    float out[2 * PIECE];
    int rate = s->ring_rate;
    pthread_mutex_lock(&s->lock);
    float tempo = s->rate;
    pthread_mutex_unlock(&s->lock);
    if (tempo != s->tempo_now)
        tempo_rate(s->tempo, s->tempo_now = tempo);
    tempo_push(s->tempo, p, frames);
    s->next_us += frames * 1e6 / rate;
    for (;;) {
        double us = s->next_us - tempo_delay(s->tempo) * 1e6 / rate;
        int n = tempo_pull(s->tempo, out, PIECE);
        if (n <= 0)
            return true;
        pthread_mutex_lock(&s->lock);
        // A quarter of a second is enough against hiccups and lets a new tempo be heard soon.
        while (!s->stop && s->gen == s->seen_gen &&
               ((int)(s->written - s->taken) > rate / 4 || sound_ring_free(s) < n))
            cond_wait_ns(&s->space, &s->lock, 100000000);
        bool good = !s->stop && s->gen == s->seen_gen;
        if (good) {
            bool ready = (int)(s->written - s->taken) >= enough(rate);
            sound_ring_put(s, out, n, us, tempo * 1e6 / rate);
            if (!ready && (int)(s->written - s->taken) >= enough(rate)) {
                pthread_mutex_unlock(&s->lock);
                s->wake(s->ctx);
                continue;
            }
        }
        pthread_mutex_unlock(&s->lock);
        if (!good)
            return false;
    }
}

static bool silence(Sound *s, double us)
{
    static const float zero[2 * PIECE];
    for (double left = us * s->ring_rate / 1e6; left >= 1; left -= PIECE)
        if (!play(s, zero, (int)MIN(left, PIECE)))
            return false;
    return true;
}

static bool set_resampler(Sound *s, const AVFrame *f)
{
    if (s->swr && s->swr_in.format == f->format && s->swr_in.rate == f->sample_rate &&
        s->swr_in.channels == f->ch_layout.nb_channels)
        return true;
    swr_free(&s->swr);
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO, in = f->ch_layout;
    if (in.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&in, f->ch_layout.nb_channels);
    if (f->sample_rate < 1000 || in.nb_channels < 1 ||
        swr_alloc_set_opts2(&s->swr, &stereo, AV_SAMPLE_FMT_FLT, s->ring_rate, &in, f->format, f->sample_rate, 0, NULL) < 0 ||
        swr_init(s->swr) < 0) {
        swr_free(&s->swr);
        return false;
    }
    s->swr_in.format = f->format;
    s->swr_in.rate = f->sample_rate;
    s->swr_in.channels = f->ch_layout.nb_channels;
    return true;
}

// Puts the frame at its place on the time line: cuts what lies before it, fills holes with silence.
static bool play_frame(Sound *s, AVFrame *f)
{
    if (f->nb_samples <= 0 || !set_resampler(s, f))
        return true;
    double us = f->best_effort_timestamp != AV_NOPTS_VALUE ? (double)f->best_effort_timestamp : s->next_us;
    if (!s->next_known) {
        s->next_us = us;
        s->next_known = true;
    }
    int cap = swr_get_out_samples(s->swr, f->nb_samples);
    float *pcm = cap > 0 ? av_malloc_array((size_t)cap, 2 * sizeof(float)) : NULL;
    u8 *planes[1] = {(u8 *)pcm};
    int n = pcm ? swr_convert(s->swr, planes, cap, (const u8 **)f->extended_data, f->nb_samples) : 0;
    double ahead = us - s->next_us;
    int skip = 0;
    bool good = true;
    if (ahead > (s->fresh ? 500 : GAP_US)) {
        if (ahead > 2e6 && demux_info(s->current).live)
            s->next_us = us;              // the stream moved on without us
        else
            good = silence(s, ahead);
    } else if (ahead < -GAP_US || (ahead < 0 && s->fresh)) {
        skip = (int)CLAMP(-ahead * s->ring_rate / 1e6, 0, MAX(n, 0));
    }
    if (n > skip) {
        s->fresh = false;
        good = good && play(s, pcm + 2 * skip, n - skip);
    }
    av_free(pcm);
    return good;
}

static void decode(Sound *s, AVPacket *pkt, AVFrame *f)
{
    if (!s->dec || avcodec_send_packet(s->dec, pkt) < 0)
        return;                           // damaged: the hole becomes silence
    while (avcodec_receive_frame(s->dec, f) >= 0) {
        bool good = play_frame(s, f);
        av_frame_unref(f);
        if (!good)
            break;
    }
}

// Follows a seek or a new source. Lock held; released while slow things happen.
static void catch_up(Sound *s)
{
    if (s->source_gen != s->current_gen) {
        Demux *old = s->current;
        s->current = s->source ? demux_ref(s->source) : NULL;
        s->current_gen = s->source_gen;
        s->drained = false;
        s->fresh = true;                  // cut the new source exactly where the old one ended
        pthread_mutex_unlock(&s->lock);
        demux_unref(old);
        if (s->dec)
            avcodec_flush_buffers(s->dec);
        pthread_mutex_lock(&s->lock);
    }
    if (s->gen != s->seen_gen) {
        i64 us = s->seek_us;
        sound_reset_clock(s, us);
        s->seen_gen = s->gen;
        s->ring_rate = s->device_rate;
        s->next_us = (double)us;
        s->next_known = us >= 0;
        s->fresh = true;
        pthread_mutex_unlock(&s->lock);
        audio_flush(s->out);
        if (s->dec)
            avcodec_flush_buffers(s->dec);
        swr_free(&s->swr);
        tempo_free(s->tempo);
        s->tempo = tempo_new(s->ring_rate);
        s->tempo_now = 1;
        pthread_mutex_lock(&s->lock);
    }
}

static void finish(Sound *s, AVFrame *f)
{
    if (s->dec) {
        decode(s, NULL, f);
        avcodec_flush_buffers(s->dec);
    }
    if (s->next_known) {                  // push the last sound out of the tempo changer
        double end = s->next_us, held = tempo_delay(s->tempo) * 1e6 / s->ring_rate;
        silence(s, held);
        s->next_us = end;
    }
    pthread_mutex_lock(&s->lock);
    if (!outdated(s))
        s->drained = true;
    pthread_mutex_unlock(&s->lock);
    s->wake(s->ctx);
}

static void *sound_main(void *arg)
{
    Sound *s = arg;
    AudioOut *out = audio_open(sound_fill, s);
    AVFrame *frame = out ? av_frame_alloc() : NULL;
    pthread_mutex_lock(&s->lock);
    s->out = out;
    s->failed = !frame;
    if (out)
        s->device_rate = audio_rate(out);
    pthread_mutex_unlock(&s->lock);
    while (frame) {
        pthread_mutex_lock(&s->lock);
        catch_up(s);
        bool stop = s->stop, drained = s->drained;
        u32 gen = s->seen_gen;
        if (!stop && !outdated(s) && drained)
            cond_wait_ns(&s->space, &s->lock, 50000000);
        pthread_mutex_unlock(&s->lock);
        if (stop)
            break;
        if (drained)
            continue;
        if (!s->current) {
            finish(s, frame);
            continue;
        }
        Packet p;
        int got = demux_get(s->current, TRACK_AUDIO, gen, 50000000, &p);
        if (got < 0) {
            finish(s, frame);
        } else if (got > 0) {
            // When a source follows another, its first packets were already played.
            bool old = s->next_known && (double)(p.pts + p.dur) < s->next_us - 200000;
            if (!old && p.codec != s->codec) {
                atomic_fetch_add(&p.codec->refs, 1);
                if (!open_decoder(s, p.codec))
                    LOGW("media: no decoder for this sound");
            }
            if (!old)
                decode(s, p.pkt, frame);
            packet_drop(&p);
        }
    }
    av_frame_free(&frame);
    audio_close(out);
    demux_unref(s->current);
    close_decoder(s);
    tempo_free(s->tempo);
    return NULL;
}

Sound *sound_new(float volume, float rate, void (*wake)(void *), void *ctx)
{
    Sound *s = NEW(Sound);
    s->ring = NEW_N(float, 2 * RING_FRAMES);
    s->volume = volume;
    s->rate = rate;
    s->wake = wake;
    s->ctx = ctx;
    s->seen_gen = UINT32_MAX;
    pthread_mutex_init(&s->lock, NULL);
    cond_init(&s->space);
    if (!thread_start(&s->thread, "pipe-sound", sound_main, s))
        s->failed = true;
    return s;
}

void sound_stop(Sound *s)
{
    pthread_mutex_lock(&s->lock);
    s->stop = true;
    pthread_cond_broadcast(&s->space);
    pthread_mutex_unlock(&s->lock);
}

void sound_free(Sound *s)
{
    if (!s)
        return;
    sound_stop(s);
    thread_join(&s->thread);
    demux_unref(s->source);
    pthread_cond_destroy(&s->space);
    pthread_mutex_destroy(&s->lock);
    free(s->ring);
    free(s);
}

void sound_source(Sound *s, Demux *d)
{
    if (d)
        demux_ref(d);
    pthread_mutex_lock(&s->lock);
    Demux *old = s->source;
    s->source = d;
    s->has_source = d != NULL;
    s->source_gen++;
    pthread_cond_broadcast(&s->space);
    pthread_mutex_unlock(&s->lock);
    demux_unref(old);
}

void sound_seek(Sound *s, i64 us, u32 gen)
{
    pthread_mutex_lock(&s->lock);
    s->gen = gen;
    s->seek_us = us;
    s->reseek = false;
    sound_reset_clock(s, us);
    pthread_cond_broadcast(&s->space);
    pthread_mutex_unlock(&s->lock);
}

void sound_run(Sound *s, bool run)
{
    pthread_mutex_lock(&s->lock);
    if (run && !s->run)
        s->starving = false;          // that was before the pause; the device may take a while to ask again
    s->run = run;
    u64 now = now_ns();
    s->idle_since = run ? 0 : s->idle_since ? s->idle_since : now;
    bool on = run || (s->device_on && now - s->idle_since < 1000000000);
    AudioOut *out = on != s->device_on ? s->out : NULL;
    if (out)
        s->device_on = on;
    pthread_mutex_unlock(&s->lock);
    if (out)
        audio_pause(out, !on);
}

void sound_volume(Sound *s, float v)
{
    pthread_mutex_lock(&s->lock);
    s->volume = CLAMP(v, 0.0f, 1.0f);
    pthread_mutex_unlock(&s->lock);
}

void sound_rate(Sound *s, float r)
{
    pthread_mutex_lock(&s->lock);
    s->rate = CLAMP(r, 0.25f, 3.0f);
    pthread_mutex_unlock(&s->lock);
}

void sound_set_start(Sound *s, i64 us)
{
    pthread_mutex_lock(&s->lock);
    if (!s->tail_known) {
        s->tail_us = (double)us;
        s->tail_known = true;
    }
    pthread_mutex_unlock(&s->lock);
}

// While it runs, a short reserve is no reason to stop; only running dry is, and `starving` tells that.
SoundInfo sound_info(Sound *s)
{
    pthread_mutex_lock(&s->lock);
    int fill = (int)(s->written - s->taken);
    bool seen = s->gen == s->seen_gen && s->ring_rate;
    SoundInfo i = {.ready = seen && (s->drained || s->run || fill >= enough(s->ring_rate)), .starving = s->starving && !s->drained,
                   .silent_end = seen && s->drained && !fill, .reseek = s->reseek, .failed = s->failed, .underruns = s->underruns,
                   .end_us = s->tail_known ? (i64)s->tail_us : INT64_MIN};
    scopy(i.codec, sizeof i.codec, s->has_source ? s->codec_name : "");
    pthread_mutex_unlock(&s->lock);
    return i;
}
