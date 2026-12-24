// Owns the audio worker and its silent clock. AudioOut owns all shared control state.
#include "audio.h"

#include <stdlib.h>

enum { SILENT_RATE = 48000, SILENT_FRAMES = 2048 };    // until a device tells its rate; room for 5 ms at any rate

struct AudioOut {
    AudioFill fill;
    void *ctx;
    Thread thread;
    atomic_uint control;
    atomic_bool stop;
    atomic_int rate;
    atomic_int_fast64_t latency;
    atomic_uint_fast64_t underruns;
    u64 silent_next;
    unsigned silent_control;
};

void audio_device_run(AudioOut *a);

bool audio_running(const AudioOut *a)
{
    return !atomic_load_explicit(&a->stop, memory_order_acquire);
}

// Bit zero is pause. The upper bits identify the most recent flush.
unsigned audio_controls(const AudioOut *a)
{
    return atomic_load_explicit(&a->control, memory_order_acquire);
}

void audio_timing(AudioOut *a, int rate, i64 latency)
{
    atomic_store_explicit(&a->rate, rate, memory_order_relaxed);
    atomic_store_explicit(&a->latency, MAX(latency, 0), memory_order_relaxed);
}

void audio_starved(AudioOut *a)
{
    atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
}

void audio_supply(AudioOut *a, float *out, int frames, int rate)
{
    int written = 0;
    if (audio_running(a) && !(audio_controls(a) & 1) && a->fill) {
        written = a->fill(a->ctx, out, frames, rate);
        if (written >= 0 && written < frames)
            audio_starved(a);
        written = CLAMP(written, 0, frames);
    }
    memset(out + (size_t)written * 2, 0, (size_t)(frames - written) * 2 * sizeof(float));
}

void audio_silent_reset(AudioOut *a)
{
    a->silent_next = 0;
}

void audio_silent_tick(AudioOut *a)
{
    // Standing in for a device that went away it keeps its rate: every change makes the player begin again.
    int rate = CLAMP(audio_rate(a), 8000, 384000), frames = rate / 200;
    audio_timing(a, rate, 0);
    unsigned control = audio_controls(a);
    u64 now = now_ns();
    if (control & 1) {
        a->silent_next = 0;
    } else {
        const u64 step = 5000000;
        if (!a->silent_next || control != a->silent_control || now - MIN(now, a->silent_next) > 4 * step)
            a->silent_next = now + step;
        if (now >= a->silent_next) {
            float scratch[SILENT_FRAMES * 2];
            audio_supply(a, scratch, frames, rate);
            a->silent_next += step;
        }
    }
    a->silent_control = control;
}

#if !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
void audio_device_run(AudioOut *a)
{
    while (audio_running(a)) {
        audio_silent_tick(a);
        sleep_ns(2000000);
    }
}
#endif

static void *run(void *arg)
{
    audio_device_run(arg);
    return NULL;
}

AudioOut *audio_open(AudioFill fill, void *ctx)
{
    AudioOut *a = NEW(AudioOut);
    a->fill = fill;
    a->ctx = ctx;
    atomic_init(&a->control, 1);
    atomic_init(&a->stop, false);
    atomic_init(&a->rate, SILENT_RATE);
    atomic_init(&a->latency, 0);
    atomic_init(&a->underruns, 0);
    if (!thread_start(&a->thread, "pipe-audio", run, a)) {
        free(a);
        return NULL;
    }
    return a;
}

void audio_pause(AudioOut *a, bool paused)
{
    if (paused)
        atomic_fetch_or_explicit(&a->control, 1, memory_order_release);
    else
        atomic_fetch_and_explicit(&a->control, ~1u, memory_order_release);
}

void audio_flush(AudioOut *a)
{
    atomic_fetch_add_explicit(&a->control, 2, memory_order_release);
}

int audio_rate(const AudioOut *a)
{
    return atomic_load_explicit(&a->rate, memory_order_relaxed);
}

i64 audio_latency_us(const AudioOut *a)
{
    return atomic_load_explicit(&a->latency, memory_order_relaxed);
}

u64 audio_underruns(const AudioOut *a)
{
    return atomic_load_explicit(&a->underruns, memory_order_relaxed);
}

void audio_close(AudioOut *a)
{
    if (!a)
        return;
    atomic_store_explicit(&a->stop, true, memory_order_release);
    thread_join(&a->thread);
    free(a);
}
