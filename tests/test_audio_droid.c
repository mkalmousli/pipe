// The Android sound output against a device like the ones in phones: it takes 40 ms at once, starts only
// when its buffer is full, and notices changes of its state only when it is written to or asked to look.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "../core/media/audio.h"
#include "fakes/aaudio.h"

struct AAudioStream {
    int state, size, burst;
    i64 written, read;
    u64 since;          // the device began to play
    int xruns;
};
static atomic_int opened, sizes, gaps, state_seen;
static struct AAudioStream device;
static atomic_bool bluetooth;   // plays, but never says that it has started, and its timestamps stand still

static void look(AAudioStream *s)        // what the real one calls updateStateMachine
{
    atomic_store(&gaps, s->xruns);
    if (s->state == AAUDIO_STREAM_STATE_STARTING && s->written - s->read >= s->size)
        s->state = AAUDIO_STREAM_STATE_STARTED, s->since = now_ns();
    bool runs = s->state == AAUDIO_STREAM_STATE_STARTED;
    if (s->state == AAUDIO_STREAM_STATE_PAUSING) s->state = AAUDIO_STREAM_STATE_PAUSED;
    if (s->state == AAUDIO_STREAM_STATE_FLUSHING) s->state = AAUDIO_STREAM_STATE_FLUSHED, s->written = s->read;
    while (runs && now_ns() - s->since > (u64)s->burst * 1000000000 / 44100) {
        s->since += (u64)s->burst * 1000000000 / 44100;
        if (s->written - s->read < s->burst) s->xruns++;
        s->read = MIN(s->read + s->burst, s->written);
    }
}
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **b) { *b = NULL; return AAUDIO_OK; }
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *b) { (void)b; return AAUDIO_OK; }
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder *b, aaudio_direction_t d) { (void)b, (void)d; }
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder *b, aaudio_format_t f) { (void)b, (void)f; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder *b, int32_t n) { (void)b, (void)n; }
void AAudioStreamBuilder_setBufferCapacityInFrames(AAudioStreamBuilder *b, int32_t n) { (void)b, (void)n; }
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *b, AAudioStream **s)
{
    (void)b;
    atomic_fetch_add(&opened, 1);
    device = (struct AAudioStream){.state = AAUDIO_STREAM_STATE_OPEN, .burst = 1764, .size = 3528};
    *s = &device;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_close(AAudioStream *s) { s->state = 0; return AAUDIO_OK; }
aaudio_format_t AAudioStream_getFormat(AAudioStream *s) { (void)s; return AAUDIO_FORMAT_PCM_FLOAT; }
int32_t AAudioStream_getChannelCount(AAudioStream *s) { (void)s; return 2; }
int32_t AAudioStream_getSampleRate(AAudioStream *s) { (void)s; return 44100; }
int32_t AAudioStream_getFramesPerBurst(AAudioStream *s) { return s->burst; }
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream *s) { (void)s; return 22050; }
aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream *s, int32_t n) { s->size = n; atomic_store(&sizes, n); return n; }
aaudio_stream_state_t AAudioStream_getState(AAudioStream *s)
{
    return s->state == AAUDIO_STREAM_STATE_STARTED && atomic_load(&bluetooth) ? AAUDIO_STREAM_STATE_STARTING : s->state;
}
aaudio_result_t AAudioStream_waitForStateChange(AAudioStream *s, aaudio_stream_state_t now, aaudio_stream_state_t *next, int64_t ns)
{
    assert(ns == 0);
    look(s);
    *next = s->state == AAUDIO_STREAM_STATE_STARTED && atomic_load(&bluetooth) ? AAUDIO_STREAM_STATE_STARTING : s->state;
    atomic_store(&state_seen, s->state);
    return *next == now ? AAUDIO_ERROR_TIMEOUT : AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream *s) { s->state = AAUDIO_STREAM_STATE_STARTING; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestPause(AAudioStream *s) { s->state = AAUDIO_STREAM_STATE_PAUSING; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestFlush(AAudioStream *s) { s->state = AAUDIO_STREAM_STATE_FLUSHING; return AAUDIO_OK; }
aaudio_result_t AAudioStream_write(AAudioStream *s, const void *p, int32_t n, int64_t ns)
{
    assert(p && ns == 0);
    look(s);
    n = (int32_t)CLAMP(s->size - (s->written - s->read), 0, n);
    s->written += n;
    look(s);
    return n;
}
int64_t AAudioStream_getFramesWritten(AAudioStream *s) { return s->written; }
int64_t AAudioStream_getFramesRead(AAudioStream *s) { look(s); return s->read; }
aaudio_result_t AAudioStream_getTimestamp(AAudioStream *s, clockid_t c, int64_t *f, int64_t *t)
{
    (void)s, (void)c;
    *f = 1, *t = (int64_t)now_ns() - 5000000;
    return atomic_load(&bluetooth) ? AAUDIO_OK : AAUDIO_ERROR_WOULD_BLOCK;
}
int32_t AAudioStream_getXRunCount(AAudioStream *s) { return s->xruns; }

#define PIPE_FAKE_AAUDIO
#include "../core/media/audio_android.c"
#include "../core/media/audio_null.c"

static atomic_int frames_given, wrong_rate;
static atomic_bool restart;   // the player notices another rate and begins again: a flush while the device is starting
static AudioOut *output;
static int fill(void *ctx, float *out, int frames, int rate)
{
    (void)ctx;
    memset(out, 0, (size_t)frames * 2 * sizeof *out);
    if (atomic_exchange(&restart, false)) audio_flush(output);
    atomic_fetch_add(rate == 44100 ? &frames_given : &wrong_rate, frames);
    return frames;
}

int main(void)
{
    AudioOut *a = audio_open(fill, NULL);
    assert(a);
    output = a;
    sleep_ns(100000000);
    for (int round = 0; round < 3; round++) {
        audio_pause(a, false);
        atomic_store(&frames_given, 0);
        sleep_ns(1000000000);
        int given = atomic_load(&frames_given), xruns = atomic_load(&gaps);
        fprintf(stderr, "round %d: %d frames in a second, %d opened, %d gaps, buffer %d\n", round, given, atomic_load(&opened), xruns, atomic_load(&sizes));
        assert(atomic_load(&opened) == 1 && given > 40000 && given < 62000);
        assert(xruns <= 1);
        assert(round || !atomic_load(&wrong_rate));   // the silent clock never had to help out
        audio_pause(a, true);
        if (round) audio_flush(a);
        sleep_ns(120000000);
        assert(atomic_load(&state_seen) != AAUDIO_STREAM_STATE_STARTED);
    }
    for (int round = 0; round < 3; round++) {   // stopped or begun again before it has started
        atomic_store(&frames_given, 0);
        atomic_store(&wrong_rate, 0);
        atomic_store(&restart, true);
        audio_pause(a, false);
        if (round == 2) {
            sleep_ns(6000000);
            audio_pause(a, true);
            sleep_ns(400000000);
            assert(atomic_load(&state_seen) != AAUDIO_STREAM_STATE_STARTED);
            audio_pause(a, false);
        }
        sleep_ns(1000000000);
        fprintf(stderr, "restart %d: %d frames, %d opened\n", round, atomic_load(&frames_given), atomic_load(&opened));
        assert(atomic_load(&opened) == 1 && atomic_load(&frames_given) > 38000 && !atomic_load(&wrong_rate));
        audio_pause(a, true);
        sleep_ns(120000000);
    }
    atomic_store(&bluetooth, true);
    for (int round = 0; round < 2; round++) {
        atomic_store(&frames_given, 0);
        audio_pause(a, false);
        sleep_ns(5000000000);
        fprintf(stderr, "bluetooth: %d frames in 5 s, %d opened, latency %d ms\n", atomic_load(&frames_given), atomic_load(&opened),
                (int)(audio_latency_us(a) / 1000));
        assert(atomic_load(&opened) == 1 && atomic_load(&frames_given) > 205000 && audio_latency_us(a) < 800000);
        audio_pause(a, true);
        sleep_ns(200000000);
        int held = atomic_load(&frames_given);
        sleep_ns(200000000);
        assert(atomic_load(&frames_given) == held && atomic_load(&state_seen) == AAUDIO_STREAM_STATE_PAUSED);
    }
    audio_close(a);
    puts("ok");
    return 0;
}
