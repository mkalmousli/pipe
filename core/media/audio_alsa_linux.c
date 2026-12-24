// Nonblocking ALSA fallback. The Linux worker owns the PCM and its pending block.
#include "audio.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <alsa/asoundlib.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>

unsigned audio_controls(const AudioOut *a);
void audio_supply(AudioOut *a, float *out, int frames, int rate);
void audio_timing(AudioOut *a, int rate, i64 latency);
void audio_starved(AudioOut *a);

enum { RATE = 48000, BLOCK = 480, QUEUE = RATE * 60 / 1000 };

typedef struct Alsa {
    void *lib;
    snd_pcm_t *pcm;
    unsigned control;
    int offset, count;
    bool paused;
    float samples[BLOCK * 2];
#define ALSA_API(X) \
    X(snd_pcm_open) X(snd_pcm_close) X(snd_pcm_set_params) X(snd_pcm_avail_update) \
    X(snd_pcm_writei) X(snd_pcm_delay) X(snd_pcm_drop) X(snd_pcm_prepare) X(snd_pcm_pause)
#define DECLARE(name) __typeof__(&name) name;
    ALSA_API(DECLARE)
#undef DECLARE
} Alsa;

void audio_alsa_close(Alsa *d)
{
    if (!d)
        return;
    if (d->pcm)
        d->snd_pcm_close(d->pcm);
    if (d->lib)
        dlclose(d->lib);
    free(d);
}

Alsa *audio_alsa_open(void)
{
    Alsa *d = NEW(Alsa);
    // NODELETE: ALSA keeps its parsed configuration in globals, unloading it would leak that every time.
    d->lib = dlopen("libasound.so.2", RTLD_LOCAL | RTLD_NOW | RTLD_NODELETE);
    if (!d->lib)
        goto fail;
#define LOAD(name) if (!(d->name = (__typeof__(d->name))dlsym(d->lib, #name))) goto fail;
    ALSA_API(LOAD)
#undef LOAD
    if (d->snd_pcm_open(&d->pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0 ||
        d->snd_pcm_set_params(d->pcm, SND_PCM_FORMAT_FLOAT, SND_PCM_ACCESS_RW_INTERLEAVED,
                              2, RATE, 1, 80000) < 0)
        goto fail;
    return d;
fail:
    audio_alsa_close(d);
    return NULL;
}

static bool discard(Alsa *d)
{
    d->count = d->offset = 0;
    d->paused = false;
    return d->snd_pcm_drop(d->pcm) >= 0 && d->snd_pcm_prepare(d->pcm) >= 0;
}

static bool recover(Alsa *d, snd_pcm_sframes_t error, AudioOut *a)
{
    if (error == -EAGAIN || error == -EINTR)
        return true;
    if (error == -EPIPE)
        audio_starved(a);
    return (error == -EPIPE || error == -ESTRPIPE) && discard(d);
}

bool audio_alsa_tick(Alsa *d, AudioOut *a)
{
    unsigned control = audio_controls(a);
    bool flush = (control ^ d->control) & ~1u;
    bool changed = (control ^ d->control) & 1;
    d->control = control;
    if (flush && !discard(d))
        return false;
    if (control & 1) {
        if (changed && !flush) {
            d->paused = d->snd_pcm_pause(d->pcm, 1) >= 0;
            if (!d->paused && !discard(d))
                return false;
        }
        audio_timing(a, RATE, 0);
        return true;
    }
    if (d->paused) {
        d->paused = false;
        if (d->snd_pcm_pause(d->pcm, 0) < 0 && !discard(d))
            return false;
    }
    snd_pcm_sframes_t avail = d->snd_pcm_avail_update(d->pcm);
    if (avail < 0)
        return recover(d, avail, a);
    snd_pcm_sframes_t delay = 0;
    int err = d->snd_pcm_delay(d->pcm, &delay);
    if (err < 0)
        return recover(d, err, a);
    delay = CLAMP(delay, 0, INT32_MAX);
    audio_timing(a, RATE, (i64)delay * 1000000 / RATE);
    int room = (int)MIN(avail, MAX(0, QUEUE - delay));
    if (d->offset == d->count) {
        if (room < BLOCK)
            return true;
        audio_supply(a, d->samples, BLOCK, RATE);
        d->offset = 0;
        d->count = BLOCK;
    }
    int want = MIN(room, d->count - d->offset);
    if (want <= 0)
        return true;
    snd_pcm_sframes_t n = d->snd_pcm_writei(d->pcm, d->samples + d->offset * 2, (snd_pcm_uframes_t)want);
    if (n < 0)
        return recover(d, n, a);
    d->offset += (int)n;
    return true;
}
#endif
