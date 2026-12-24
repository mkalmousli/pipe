// Owns the Linux audio worker's asynchronous PulseAudio connection and fallback routing.
#include "audio.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#include <pulse/pulseaudio.h>

bool audio_running(const AudioOut *a);
unsigned audio_controls(const AudioOut *a);
void audio_timing(AudioOut *a, int rate, i64 latency);
void audio_starved(AudioOut *a);
void audio_supply(AudioOut *a, float *out, int frames, int rate);
void audio_silent_tick(AudioOut *a);
void audio_silent_reset(AudioOut *a);

typedef struct Alsa Alsa;
Alsa *audio_alsa_open(void);
void audio_alsa_close(Alsa *d);
bool audio_alsa_tick(Alsa *d, AudioOut *a);

#define PULSE_API(X) \
    X(pa_mainloop_new) X(pa_mainloop_free) X(pa_mainloop_get_api) X(pa_mainloop_iterate) \
    X(pa_context_new) X(pa_context_connect) X(pa_context_get_state) X(pa_context_disconnect) X(pa_context_unref) \
    X(pa_stream_new) X(pa_stream_connect_playback) X(pa_stream_get_state) X(pa_stream_disconnect) X(pa_stream_unref) \
    X(pa_stream_set_underflow_callback) X(pa_stream_cork) X(pa_stream_flush) X(pa_stream_get_latency) \
    X(pa_stream_set_buffer_attr) X(pa_stream_writable_size) X(pa_stream_begin_write) X(pa_stream_cancel_write) \
    X(pa_stream_write) X(pa_operation_unref)

enum { RATE = 48000, FRAME_BYTES = 2 * sizeof(float), MS_BYTES = RATE * FRAME_BYTES / 1000 };

typedef struct Pulse {
    void *lib;
    pa_mainloop *loop;
    pa_context *context;
    pa_stream *stream;
    AudioOut *out;
    unsigned control, target_ms, underflows;
    bool ready, wrote, failed, flushing;
    u64 deadline, last_adapt;
#define DECLARE(name) __typeof__(&name) name;
    PULSE_API(DECLARE)
#undef DECLARE
} Pulse;

static void load(Pulse *p)
{
    p->lib = dlopen("libpulse.so.0", RTLD_LOCAL | RTLD_NOW);
    if (!p->lib)
        return;
#define LOAD(name) if (!(p->name = (__typeof__(p->name))dlsym(p->lib, #name))) goto fail;
    PULSE_API(LOAD)
#undef LOAD
    return;
fail:
    dlclose(p->lib);
    p->lib = NULL;
}

static void disconnect(Pulse *p)
{
    if (p->stream) {
        p->pa_stream_disconnect(p->stream);
        p->pa_stream_unref(p->stream);
        p->stream = NULL;
    }
    if (p->context) {
        p->pa_context_disconnect(p->context);
        p->pa_context_unref(p->context);
        p->context = NULL;
    }
    if (p->loop) {
        p->pa_mainloop_free(p->loop);
        p->loop = NULL;
    }
    p->ready = p->wrote = p->failed = p->flushing = false;
    p->control = 1;
    p->underflows = 0;
}

static bool connect_server(Pulse *p, u64 now)
{
    p->deadline = now + UINT64_C(750000000);
    p->loop = p->pa_mainloop_new();
    if (!p->loop)
        return false;
    p->context = p->pa_context_new(p->pa_mainloop_get_api(p->loop), "pipe");
    return p->context && p->pa_context_connect(p->context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0;
}

static pa_buffer_attr attributes(const Pulse *p)
{
    return (pa_buffer_attr){
        .maxlength = 150 * MS_BYTES, .tlength = p->target_ms * MS_BYTES,
        .prebuf = UINT32_MAX, .minreq = 10 * MS_BYTES, .fragsize = UINT32_MAX
    };
}

static void underflow(pa_stream *s, void *ctx)
{
    (void)s;
    Pulse *p = ctx;
    if (p->wrote && !p->flushing && !(audio_controls(p->out) & 1)) {
        ++p->underflows;
        audio_starved(p->out);
    }
}

static void flushed(pa_stream *s, int success, void *ctx)
{
    (void)s;
    Pulse *p = ctx;
    p->flushing = false;
    p->failed = !success;
}

static void acknowledged(pa_stream *s, int success, void *ctx)
{
    (void)s;
    Pulse *p = ctx;
    if (!success)
        p->failed = true;
}

static bool connect_stream(Pulse *p)
{
    const pa_sample_spec spec = {PA_SAMPLE_FLOAT32NE, RATE, 2};
    p->stream = p->pa_stream_new(p->context, "Playback", &spec, NULL);
    if (!p->stream)
        return false;
    p->pa_stream_set_underflow_callback(p->stream, underflow, p);
    pa_buffer_attr attr = attributes(p);
    return p->pa_stream_connect_playback(p->stream, NULL, &attr,
        PA_STREAM_START_CORKED | PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE |
        PA_STREAM_INTERPOLATE_TIMING, NULL, NULL) >= 0;
}

static bool poll_server(Pulse *p, u64 now)
{
    if (p->pa_mainloop_iterate(p->loop, 0, NULL) < 0 || p->failed)
        return false;
    pa_context_state_t cs = p->pa_context_get_state(p->context);
    if (!PA_CONTEXT_IS_GOOD(cs) || (!p->ready && now >= p->deadline))
        return false;
    if (cs != PA_CONTEXT_READY)
        return true;
    if (!p->stream && !connect_stream(p))
        return false;
    pa_stream_state_t ss = p->pa_stream_get_state(p->stream);
    p->ready = ss == PA_STREAM_READY;
    return PA_STREAM_IS_GOOD(ss);
}

static bool controls(Pulse *p)
{
    unsigned control = audio_controls(p->out);
    unsigned changed = p->control ^ control;
    if (changed & ~1u) {
        pa_operation *op = p->pa_stream_flush(p->stream, flushed, p);
        if (!op)
            return false;
        p->pa_operation_unref(op);
        p->flushing = true;
        p->wrote = false;
    }
    if (changed & 1) {
        pa_operation *op = p->pa_stream_cork(p->stream, control & 1, acknowledged, p);
        if (!op)
            return false;
        p->pa_operation_unref(op);
    }
    p->control = control;
    return true;
}

static bool render(Pulse *p, u64 now)
{
    if (p->flushing)
        return true;
    if (!controls(p))
        return false;
    if (p->flushing || (p->control & 1)) {
        audio_timing(p->out, RATE, 0);
        return true;
    }
    if (p->underflows && now - p->last_adapt >= UINT64_C(1000000000)) {
        p->underflows = 0;
        p->last_adapt = now;
        if (p->target_ms < 100) {
            p->target_ms += 10;
            pa_buffer_attr attr = attributes(p);
            pa_operation *op = p->pa_stream_set_buffer_attr(p->stream, &attr, NULL, NULL);
            if (op)
                p->pa_operation_unref(op);
        }
    }

    pa_usec_t latency;
    int negative;
    if (p->pa_stream_get_latency(p->stream, &latency, &negative) == 0)
        audio_timing(p->out, RATE, negative ? 0 : (i64)MIN(latency, (pa_usec_t)INT64_MAX));
    else if (!p->wrote)
        audio_timing(p->out, RATE, 0);

    size_t writable = p->pa_stream_writable_size(p->stream);
    if (writable == (size_t)-1)
        return false;
    size_t bytes = MIN(writable, (size_t)20 * MS_BYTES);
    if (bytes < (size_t)2 * MS_BYTES)
        return true;
    void *samples = NULL;
    if (p->pa_stream_begin_write(p->stream, &samples, &bytes) < 0)
        return false;
    bytes -= bytes % FRAME_BYTES;
    if (!bytes) {
        p->pa_stream_cancel_write(p->stream);
        return true;
    }
    audio_supply(p->out, samples, (int)(bytes / FRAME_BYTES), RATE);
    if (p->pa_stream_write(p->stream, samples, bytes, NULL, 0, PA_SEEK_RELATIVE) < 0)
        return false;
    p->wrote = true;
    return true;
}

void audio_device_run(AudioOut *a)
{
    Pulse p = {.out = a, .target_ms = 70, .control = 1};
    Alsa *alsa = NULL;
    u64 pulse_retry = 0, alsa_retry = 0;
    load(&p);
    while (audio_running(a)) {
        u64 now = now_ns();
        bool pulse_ok = true;
        if (p.lib && !p.loop && now >= pulse_retry)
            pulse_ok = connect_server(&p, now);
        if (pulse_ok && p.loop)
            pulse_ok = poll_server(&p, now);
        if (pulse_ok && p.ready) {
            if (alsa) {
                audio_alsa_close(alsa);
                alsa = NULL;
            }
            pulse_ok = render(&p, now);
        }
        if (!pulse_ok) {
            disconnect(&p);
            pulse_retry = now + UINT64_C(500000000);
        }
        if (p.ready) {
            audio_silent_reset(a);
        } else {
            if (!alsa && !p.loop && now >= alsa_retry) {
                alsa_retry = now + UINT64_C(2000000000);
                alsa = audio_alsa_open();
            }
            if (alsa && !audio_alsa_tick(alsa, a)) {
                audio_alsa_close(alsa);
                alsa = NULL;
                alsa_retry = now + UINT64_C(2000000000);
            }
            if (alsa)
                audio_silent_reset(a);
            else
                audio_silent_tick(a);
        }
        sleep_ns(2000000);
    }
    audio_alsa_close(alsa);
    disconnect(&p);
    if (p.lib)
        dlclose(p.lib);
}
#endif
