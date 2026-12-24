// Ring between decoder and device, and the clock derived from what the device takes.
#include "sound_int.h"

void sound_reset_clock(Sound *s, i64 us)
{
    s->taken = s->written;
    s->n_marks = s->first_mark = 0;
    s->n_anchors = 0;
    s->tail_us = (double)us;
    s->tail_known = us >= 0;
    s->gain = 0;
    s->drained = s->starving = false;
}

int sound_ring_free(Sound *s) { return s->n_marks >= MARKS ? 0 : RING_FRAMES - (int)(s->written - s->taken); }

void sound_ring_put(Sound *s, const float *p, int frames, double us, double step)
{
    const Mark *last = s->n_marks ? &s->marks[(s->first_mark + s->n_marks - 1) % MARKS] : NULL;
    double expected = last ? last->us + (double)(s->written - last->frame) * last->step : 0;
    if (!last || last->step != step || fabs(expected - us) > 100)
        s->marks[(s->first_mark + s->n_marks++) % MARKS] = (Mark){s->written, us, step};
    if (!s->tail_known) {
        s->tail_us = us;
        s->tail_known = true;
    }
    for (int done = 0; done < frames;) {
        int at = (int)((s->written + (u64)done) % RING_FRAMES), n = MIN(frames - done, RING_FRAMES - at);
        memcpy(s->ring + 2 * at, p + 2 * done, (size_t)n * 2 * sizeof(float));
        done += n;
    }
    s->written += (u64)frames;
}

// Device latencies jitter by milliseconds and would make the picture stutter, so follow them slowly.
static void add_anchor(Sound *s, u64 at_ns, double us, double step, int frames, int rate)
{
    double frame_ns = 1e9 / rate, slope = step / frame_ns;
    if (s->n_anchors) {
        const Anchor *a = &s->anchors[(s->n_anchors - 1) % ANCHORS];
        double end_us = a->us + a->len_ns * a->step_ns, off = (double)(i64)(at_ns - a->at_ns) - a->len_ns;
        if (fabs(end_us - us) < 1000 && fabs(off) < 40e6)
            at_ns = a->at_ns + (u64)(a->len_ns + off * 0.05);
    }
    s->anchors[s->n_anchors++ % ANCHORS] = (Anchor){at_ns, us, slope, frames * frame_ns};
}

static void advance_gain(Sound *s, float *out, int n, int rate)
{
    float target = s->run ? s->volume : 0, step = 1.0f / (0.012f * (float)rate);
    for (int i = 0; i < n; i++) {
        s->gain = s->gain < target ? MIN(s->gain + step, target) : MAX(s->gain - step, target);
        out[2 * i] *= s->gain;
        out[2 * i + 1] *= s->gain;
    }
}

int sound_fill(void *ctx, float *out, int frames, int rate)
{
    Sound *s = ctx;
    u64 at = now_ns() + (u64)MAX(audio_latency_us(s->out), 0) * 1000;
    bool tell = false;
    int done = 0;
    pthread_mutex_lock(&s->lock);
    if (rate != s->device_rate) {
        s->device_rate = rate;
        s->reseek |= s->ring_rate && s->ring_rate != rate;
        tell = true;
    }
    bool usable = s->seen_gen == s->gen && s->ring_rate == rate && (s->run || s->gain > 0);
    if (!usable) {
        memset(out, 0, (size_t)frames * 2 * sizeof(float));
        pthread_mutex_unlock(&s->lock);
        if (tell)
            s->wake(s->ctx);
        return frames;
    }
    while (done < frames && s->taken < s->written) {
        while (s->n_marks > 1 && s->marks[(s->first_mark + 1) % MARKS].frame <= s->taken) {
            s->first_mark = (s->first_mark + 1) % MARKS;
            s->n_marks--;
        }
        const Mark *m = &s->marks[s->first_mark];
        u64 end = s->n_marks > 1 ? s->marks[(s->first_mark + 1) % MARKS].frame : s->written;
        int ring_at = (int)(s->taken % RING_FRAMES);
        int n = (int)MIN((u64)MIN(frames - done, RING_FRAMES - ring_at), end - s->taken);
        double us = m->us + (double)(s->taken - m->frame) * m->step;
        memcpy(out + 2 * done, s->ring + 2 * ring_at, (size_t)n * 2 * sizeof(float));
        add_anchor(s, at + (u64)(done * 1e9 / rate), us, m->step, n, rate);
        s->tail_us = us + n * m->step;
        s->taken += (u64)n;
        done += n;
    }
    if (done < frames && s->run && s->tail_known && s->drained) {     // the picture may go on for longer
        int n = frames - done;
        double step = s->rate * 1e6 / rate;
        memset(out + 2 * done, 0, (size_t)n * 2 * sizeof(float));
        add_anchor(s, at + (u64)(done * 1e9 / rate), s->tail_us, step, n, rate);
        s->tail_us += n * step;
        done = frames;
    }
    advance_gain(s, out, done, rate);
    if (done < frames && !s->run) {
        memset(out + 2 * done, 0, (size_t)(frames - done) * 2 * sizeof(float));
        s->gain = 0;
        done = frames;
    }
    if (done < frames) {
        s->gain = 0;
        tell |= !s->starving;
        s->underruns += !s->starving;
        s->starving = true;
    } else if (s->run) {
        s->starving = false;
    }
    pthread_cond_signal(&s->space);
    pthread_mutex_unlock(&s->lock);
    if (tell)
        s->wake(s->ctx);
    return done;
}

i64 sound_clock(Sound *s, u64 at)
{
    pthread_mutex_lock(&s->lock);
    bool known = s->tail_known;
    double us = s->tail_us;
    u32 kept = MIN(s->n_anchors, (u32)ANCHORS);
    for (u32 i = 1; i <= kept; i++) {
        const Anchor *a = &s->anchors[(s->n_anchors - i) % ANCHORS];
        double in = (double)(i64)(at - a->at_ns);
        us = a->us + CLAMP(in, 0, a->len_ns) * a->step_ns;
        if (in >= 0)
            break;
    }
    pthread_mutex_unlock(&s->lock);
    return known ? (i64)MAX(us, 0) : -1;
}
