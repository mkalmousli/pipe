// Stereo WSOLA. Tempo owns the input FIFO and two synthesis hops.
#include "audio.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

struct Tempo {
    float *input, *tail, *block, *fade;
    size_t first, end, cap;
    double cursor, consumed, pending, block_rate;
    int hop, search, stride, read, count;
    float rate;
    bool overlap;
};

Tempo *tempo_new(int sample_rate)
{
    if (sample_rate <= 0 || sample_rate > 768000)
        return NULL;
    Tempo *t = NEW(Tempo);
    t->rate = 1;
    t->hop = MAX(8, sample_rate / 50);
    t->search = MAX(2, sample_rate / 100);
    t->stride = MAX(1, sample_rate / 12000);
    t->cap = MAX((size_t)sample_rate, 8u * (size_t)t->hop);
    t->input = NEW_N(float, t->cap * 2);
    t->tail = NEW_N(float, (size_t)t->hop * 2);
    t->block = NEW_N(float, (size_t)t->hop * 2);
    t->fade = NEW_N(float, t->hop);
    for (int i = 0; i < t->hop; ++i)
        t->fade[i] = (float)(0.5 - 0.5 * cos(3.141592653589793 * i / (t->hop - 1)));
    return t;
}

void tempo_free(Tempo *t)
{
    if (!t)
        return;
    free(t->input);
    free(t->tail);
    free(t->block);
    free(t->fade);
    free(t);
}

void tempo_rate(Tempo *t, float rate)
{
    if (isfinite(rate))
        t->rate = CLAMP(rate, 0.25f, 3.0f);
}

void tempo_reset(Tempo *t)
{
    t->first = t->end = 0;
    t->cursor = t->consumed = t->pending = 0;
    t->read = t->count = 0;
    t->overlap = false;
}

void tempo_push(Tempo *t, const float *in, int frames)
{
    if (frames <= 0)
        return;
    size_t n = (size_t)frames;
    if (n > t->cap - t->end && t->first) {
        memmove(t->input, t->input + t->first * 2, (t->end - t->first) * 2 * sizeof(float));
        t->end -= t->first;
        t->cursor -= (double)t->first;
        t->consumed -= (double)t->first;
        t->first = 0;
    }
    if (n > t->cap - t->end) {
        const size_t max_frames = SIZE_MAX / (2 * sizeof(float));
        if (n > max_frames - t->end)
            abort();
        t->cap = MAX(t->end + n, t->cap + t->cap / 2);
        t->cap = MIN(t->cap, max_frames);
        t->input = xrealloc(t->input, t->cap * 2 * sizeof(float));
    }
    memcpy(t->input + t->end * 2, in, n * 2 * sizeof(float));
    t->end += n;
}

static float similarity(const Tempo *t, size_t start, int stride)
{
#ifdef __clang__
#pragma clang fp reassociate(on)
#endif
    const float *a = t->tail;
    const float *b = t->input + start * 2;
    float ll = 0, rr = 0, el = 0, er = 0;
    for (int i = 0; i < t->hop * 2; i += stride * 2) {
        ll += a[i] * b[i];
        rr += a[i + 1] * b[i + 1];
        el += b[i] * b[i];
        er += b[i + 1] * b[i + 1];
    }
    return (ll + rr) / sqrtf(el + er + 1e-12f);
}

static float score(const Tempo *t, size_t pos, size_t center, int stride, float scale)
{
    double distance = fabs((double)pos - (double)center) / t->search;
    return similarity(t, pos, stride) - (float)distance * scale * 0.01f;
}

static size_t match(const Tempo *t, size_t center)
{
    if (!t->overlap)
        return center;
    const size_t radius = (size_t)t->search;
    const size_t lo = MAX(t->first, center - MIN(center, radius));
    const size_t hi = center + radius;
    const size_t step = (size_t)t->stride;
    size_t best = center;
    float scale = fabsf(similarity(t, center, t->stride));
    float high = similarity(t, center, t->stride);
    for (size_t pos = lo; pos <= hi; pos += step) {
        float s = score(t, pos, center, t->stride, scale);
        if (s > high) {
            high = s;
            best = pos;
        }
    }
    if (step == 1)
        return best;
    const size_t begin = MAX(lo, best - MIN(best, step - 1));
    const size_t end = MIN(hi, best + step - 1);
    scale = fabsf(similarity(t, center, 1));
    high = score(t, best, center, 1, scale);
    for (size_t pos = begin; pos <= end; ++pos) {
        float s = score(t, pos, center, 1, scale);
        if (s > high) {
            high = s;
            best = pos;
        }
    }
    return best;
}

static bool synthesize(Tempo *t)
{
    size_t center = (size_t)t->cursor;
    bool unity = t->rate == 1;
    size_t lookahead = (size_t)t->hop;
    if (!unity)
        lookahead = MAX(lookahead * 2 + (t->overlap ? (size_t)t->search : 0),
                        (size_t)ceil(t->hop * (double)t->rate));
    if (lookahead > t->end - center)
        return false;

    size_t start = unity ? center : match(t, center);
    const float *in = t->input + start * 2;
    if (t->overlap) {
        for (int i = 0; i < t->hop; ++i) {
            float w = t->fade[i];
            t->block[2 * i] = t->tail[2 * i] * (1 - w) + in[2 * i] * w;
            t->block[2 * i + 1] = t->tail[2 * i + 1] * (1 - w) + in[2 * i + 1] * w;
        }
    } else {
        memcpy(t->block, in, (size_t)t->hop * 2 * sizeof(float));
    }
    if (!unity)
        memcpy(t->tail, in + t->hop * 2, (size_t)t->hop * 2 * sizeof(float));
    t->overlap = !unity;
    t->read = 0;
    t->count = t->hop;
    t->block_rate = t->rate;
    t->pending = t->hop * t->block_rate;
    t->cursor += t->pending;
    size_t discard = (size_t)t->cursor;
    t->first = discard - MIN(discard, (size_t)t->search);
    return true;
}

int tempo_pull(Tempo *t, float *out, int max_frames)
{
    int written = 0;
    while (written < max_frames) {
        if (t->read == t->count && t->rate == 1 && !t->overlap) {
            size_t start = (size_t)t->cursor;
            int n = (int)MIN((size_t)(max_frames - written), t->end - start);
            memcpy(out + (size_t)written * 2, t->input + start * 2, (size_t)n * 2 * sizeof(float));
            t->cursor += n;
            t->consumed = t->cursor;
            t->first = (size_t)t->cursor;
            return written + n;
        }
        if (t->read == t->count && !synthesize(t))
            break;
        int n = MIN(max_frames - written, t->count - t->read);
        memcpy(out + (size_t)written * 2, t->block + t->read * 2, (size_t)n * 2 * sizeof(float));
        t->read += n;
        t->consumed += n * t->block_rate;
        if (t->read == t->count)
            t->consumed = t->cursor;
        written += n;
    }
    return written;
}

double tempo_delay(const Tempo *t)
{
    return MAX(0.0, (double)t->end - t->consumed);
}
