// AAudio playback on the joinable worker. Android owns the native stream buffers.
#include "audio.h"

#if defined __ANDROID__ || defined PIPE_FAKE_AAUDIO
#ifdef PIPE_FAKE_AAUDIO   // tests/test_audio_droid.c
#include "../../tests/fakes/aaudio.h"
#define LIBRARY NULL      // the program itself
#else
#include <aaudio/AAudio.h>
#define LIBRARY "libaaudio.so"
#endif
#include <dlfcn.h>
#include <sys/resource.h>
#include <time.h>

bool audio_running(const AudioOut *a);
unsigned audio_controls(const AudioOut *a);
void audio_timing(AudioOut *a, int rate, i64 latency);
void audio_starved(AudioOut *a);
void audio_supply(AudioOut *a, float *out, int frames, int rate);
void audio_silent_tick(AudioOut *a);
void audio_silent_reset(AudioOut *a);

#define AAUDIO_CALLS(X) \
    X(AAudio_createStreamBuilder) X(AAudioStreamBuilder_delete) X(AAudioStreamBuilder_setDirection) \
    X(AAudioStreamBuilder_setFormat) X(AAudioStreamBuilder_setChannelCount) \
    X(AAudioStreamBuilder_setBufferCapacityInFrames) X(AAudioStreamBuilder_openStream) \
    X(AAudioStream_close) X(AAudioStream_getFormat) X(AAudioStream_getChannelCount) X(AAudioStream_getSampleRate) \
    X(AAudioStream_getBufferCapacityInFrames) X(AAudioStream_setBufferSizeInFrames) X(AAudioStream_getState) X(AAudioStream_waitForStateChange) X(AAudioStream_getFramesPerBurst) \
    X(AAudioStream_requestStart) X(AAudioStream_requestPause) X(AAudioStream_requestFlush) X(AAudioStream_write) \
    X(AAudioStream_getFramesWritten) X(AAudioStream_getFramesRead) X(AAudioStream_getTimestamp) \
    X(AAudioStream_getXRunCount)

enum { BLOCK = 480 };

typedef struct AndroidAudio {
    void *lib;
    AAudioStream *stream;
    int rate, burst, target, capacity, offset, count, xruns;
    unsigned control;
    bool flush;
    u64 deadline;
    i64 read_before;     // frames the device had taken when it was asked to start
    float samples[BLOCK * 2];
#define DECLARE(name) __typeof__(&name) name;
    AAUDIO_CALLS(DECLARE)
#undef DECLARE
} AndroidAudio;

static void load(AndroidAudio *d)
{
    d->lib = dlopen(LIBRARY, RTLD_LOCAL | RTLD_NOW);
    if (!d->lib)
        return;
#define LOAD(name) if (!(d->name = (__typeof__(d->name))dlsym(d->lib, #name))) goto fail;
    AAUDIO_CALLS(LOAD)
#undef LOAD
    return;
fail:
    dlclose(d->lib);
    d->lib = NULL;
}

static void close_stream(AndroidAudio *d)
{
    if (d->stream)
        d->AAudioStream_close(d->stream);
    d->stream = NULL;
    d->count = d->offset = 0;
    d->control = 0;
    d->flush = false;
    d->deadline = 0;
}

static bool open_stream(AndroidAudio *d)
{
    AAudioStreamBuilder *builder = NULL;
    if (d->AAudio_createStreamBuilder(&builder) != AAUDIO_OK)
        return false;
    d->AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    d->AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    d->AAudioStreamBuilder_setChannelCount(builder, 2);
    d->AAudioStreamBuilder_setBufferCapacityInFrames(builder, 24000);
    aaudio_result_t result = d->AAudioStreamBuilder_openStream(builder, &d->stream);
    d->AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK)
        return false;
    d->rate = d->AAudioStream_getSampleRate(d->stream);
    d->capacity = d->AAudioStream_getBufferCapacityInFrames(d->stream);
    if (d->rate <= 0 || d->rate > 768000 || d->capacity <= 0 ||
        d->AAudioStream_getFormat(d->stream) != AAUDIO_FORMAT_PCM_FLOAT ||
        d->AAudioStream_getChannelCount(d->stream) != 2)
        return false;
    // The mixer takes whole bursts, 40 ms and more on some phones: with less than three in hand every hiccup is heard.
    // The clock knows about the delay, so a video loses nothing by it.
    d->burst = CLAMP(d->AAudioStream_getFramesPerBurst(d->stream), 1, d->capacity);
    d->target = d->AAudioStream_setBufferSizeInFrames(d->stream, MIN(d->capacity, MAX(d->rate * 120 / 1000, 3 * d->burst)));
    d->xruns = d->AAudioStream_getXRunCount(d->stream);
    return d->target > 0;
}

// `mute`: silence only, nothing is asked for.
static bool render(AndroidAudio *d, AudioOut *a, u64 now, bool mute)
{
    AAudioStream *s = d->stream;
    i64 written = d->AAudioStream_getFramesWritten(s);
    i64 read = d->AAudioStream_getFramesRead(s);
    if (written < 0 || read < 0)
        return false;
    i64 queued = CLAMP(written - read, 0, d->capacity);
    i64 latency = queued * 1000000 / d->rate;
    i64 position, nanos;
    if (d->AAudioStream_getTimestamp(s, CLOCK_MONOTONIC, &position, &nanos) == AAUDIO_OK &&
        position >= 0 && nanos >= 0 && (u64)nanos <= now && now - (u64)nanos < 500000000) {
        i64 ahead = CLAMP(written - position, 0, (i64)d->rate);
        // Some Bluetooth devices report a position that stands still: believe only delays that exist.
        latency = CLAMP(ahead * 1000000 / d->rate - (i64)((now - (u64)nanos) / 1000), 0, latency + 500000);
    }
    audio_timing(a, d->rate, latency);

    int xruns = d->AAudioStream_getXRunCount(s);
    if (xruns > d->xruns && d->xruns >= 0) {
        audio_starved(a);
        int more = d->AAudioStream_setBufferSizeInFrames(s, MIN(d->capacity, d->target + d->burst));
        d->target = more > 0 ? more : d->target;
    }
    d->xruns = xruns;
    int available = d->target - (int)queued;
    if (d->offset == d->count) {
        int chunk = MIN(BLOCK, MAX(1, MIN(d->rate / 100, d->target / 2)));
        if (available < chunk)
            return true;
        if (mute)
            memset(d->samples, 0, sizeof d->samples);
        else
            audio_supply(a, d->samples, chunk, d->rate);
        d->count = chunk;
        d->offset = 0;
    }
    int want = MIN(available, d->count - d->offset);
    if (want <= 0)
        return true;
    int n = d->AAudioStream_write(s, d->samples + d->offset * 2, want, 0);
    if (n < 0)
        return n == AAUDIO_ERROR_WOULD_BLOCK || n == AAUDIO_ERROR_TIMEOUT;
    d->offset += n;
    return true;
}

static bool tick(AndroidAudio *d, AudioOut *a, u64 now)
{
    unsigned control = audio_controls(a);
    if ((control ^ d->control) & ~1u) {
        d->offset = d->count = 0;
        d->flush = true;
    }
    d->control = control;
    // getState() alone repeats what was last noticed; asking for a change makes the stream look.
    aaudio_stream_state_t state = d->AAudioStream_getState(d->stream), next = state;
    if (d->AAudioStream_waitForStateChange(d->stream, state, &next, 0) == AAUDIO_OK)
        state = next;
    // Android calls it started once the far end reports progress, which over Bluetooth can take seconds or never
    // come. What counts is that the device takes sound.
    if (state == AAUDIO_STREAM_STATE_STARTING && d->AAudioStream_getFramesRead(d->stream) > d->read_before)
        state = AAUDIO_STREAM_STATE_STARTED;
    switch (state) {
    case AAUDIO_STREAM_STATE_STARTING:
        // Many devices start only when their buffer is full, and can pause only after that. So it is filled even
        // when the sound is not wanted any more; waiting here instead would last until the deadline.
        return now < d->deadline && render(d, a, now, (control & 1) || d->flush);
    case AAUDIO_STREAM_STATE_PAUSING:
    case AAUDIO_STREAM_STATE_FLUSHING:
        return now < d->deadline;
    case AAUDIO_STREAM_STATE_STARTED:
        if ((control & 1) || d->flush) {
            audio_timing(a, d->rate, 0);
            d->deadline = now + 1000000000;
            return d->AAudioStream_requestPause(d->stream) == AAUDIO_OK;
        }
        return render(d, a, now, false);
    case AAUDIO_STREAM_STATE_PAUSED:
        if (d->flush) {
            d->flush = false;
            d->deadline = now + 1000000000;
            return d->AAudioStream_requestFlush(d->stream) == AAUDIO_OK;
        }
        break;
    case AAUDIO_STREAM_STATE_OPEN:
    case AAUDIO_STREAM_STATE_FLUSHED:
        d->flush = false;
        break;
    default:
        return false;
    }
    audio_timing(a, d->rate, 0);
    if (control & 1)
        return true;
    d->deadline = now + 5000000000;      // Bluetooth takes its time to wake up
    d->read_before = d->AAudioStream_getFramesRead(d->stream);
    return d->AAudioStream_requestStart(d->stream) == AAUDIO_OK;
}

void audio_device_run(AudioOut *a)
{
    AndroidAudio d = {0};
    setpriority(PRIO_PROCESS, 0, -16);    // like Android's own sound threads; failing is no harm
    load(&d);
    u64 retry = 0;
    while (audio_running(a)) {
        u64 now = now_ns();
        if (d.lib && !d.stream && now >= retry && !open_stream(&d)) {
            close_stream(&d);
            retry = now + 500000000;
        }
        if (d.stream && !tick(&d, a, now)) {
            close_stream(&d);
            retry = now + 250000000;
        }
        if (d.stream)
            audio_silent_reset(a);
        else
            audio_silent_tick(a);
        sleep_ns(2000000);
    }
    close_stream(&d);
    if (d.lib)
        dlclose(d.lib);
}
#endif
