// AudioQueue playback. The worker's private run loop delivers its buffer callbacks.
#include "audio.h"

#ifdef __APPLE__
#include <dlfcn.h>
#include <math.h>

bool audio_running(const AudioOut *a);
unsigned audio_controls(const AudioOut *a);
void audio_timing(AudioOut *a, int rate, i64 latency);
void audio_starved(AudioOut *a);
void audio_supply(AudioOut *a, float *out, int frames, int rate);
void audio_silent_tick(AudioOut *a);
void audio_silent_reset(AudioOut *a);

typedef struct OpaqueAudioQueue *Queue;
typedef const struct __CFString *CFString;
typedef struct __CFRunLoop *CFRunLoop;
typedef struct QueueBuffer {
    const u32 capacity;
    void *const data;
    u32 bytes;
    void *user;
    const u32 packet_capacity;
    void *const packets;
    u32 packet_count;
} *Buffer;

typedef struct StreamFormat {
    double rate;
    u32 format, flags, bytes_packet, frames_packet, bytes_frame, channels, bits, reserved;
} StreamFormat;

typedef struct TimeStamp {
    double sample;
    u64 host;
    double scalar;
    u64 word_clock;
    struct {
        int16_t subframes, divisor;
        u32 counter, type, flags;
        int16_t hours, minutes, seconds, frames;
    } smpte;
    u32 flags, reserved;
} TimeStamp;

typedef struct Property { u32 selector, scope, element; } Property;
typedef void (*QueueCallback)(void *, Queue, Buffer);

enum { RATE = 48000, FRAMES = RATE / 50, BUFFERS = 4, ALL = (1 << BUFFERS) - 1 };

typedef struct MacAudio {
    void *toolbox, *foundation, *core;
    Queue queue;
    Buffer buffers[BUFFERS];
    CFString mode;
    CFRunLoop runloop;
    u32 device;
    i64 sent, returned, hardware;
    unsigned available, control;
    bool started;
    u64 device_poll;
    i32 (*new_output)(const StreamFormat *, QueueCallback, void *, CFRunLoop, CFString, u32, Queue *);
    i32 (*allocate)(Queue, u32, Buffer *);
    i32 (*enqueue)(Queue, Buffer, u32, const void *);
    i32 (*start)(Queue, const TimeStamp *);
    i32 (*pause)(Queue);
    i32 (*stop)(Queue, unsigned char);
    i32 (*dispose)(Queue, unsigned char);
    i32 (*current_time)(Queue, void *, TimeStamp *, unsigned char *);
    CFRunLoop (*current_loop)(void);
    i32 (*run_mode)(CFString, double, unsigned char);
    i32 (*get_property)(u32, const Property *, u32, const void *, u32 *, void *);
} MacAudio;

static bool load(MacAudio *d)
{
    d->toolbox = dlopen("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox", RTLD_NOW | RTLD_LOCAL);
    d->foundation = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW | RTLD_LOCAL);
    d->core = dlopen("/System/Library/Frameworks/CoreAudio.framework/CoreAudio", RTLD_NOW | RTLD_LOCAL);
    if (!d->toolbox || !d->foundation || !d->core)
        return false;
#define LOAD(lib, member, symbol) \
    if (!(d->member = (__typeof__(d->member))dlsym(d->lib, #symbol))) return false
    LOAD(toolbox, new_output, AudioQueueNewOutput);
    LOAD(toolbox, allocate, AudioQueueAllocateBuffer);
    LOAD(toolbox, enqueue, AudioQueueEnqueueBuffer);
    LOAD(toolbox, start, AudioQueueStart);
    LOAD(toolbox, pause, AudioQueuePause);
    LOAD(toolbox, stop, AudioQueueStop);
    LOAD(toolbox, dispose, AudioQueueDispose);
    LOAD(toolbox, current_time, AudioQueueGetCurrentTime);
    LOAD(foundation, current_loop, CFRunLoopGetCurrent);
    LOAD(foundation, run_mode, CFRunLoopRunInMode);
    LOAD(core, get_property, AudioObjectGetPropertyData);
#undef LOAD
    const CFString *mode = dlsym(d->foundation, "kCFRunLoopDefaultMode");
    if (!mode)
        return false;
    d->mode = *mode;
    d->runloop = d->current_loop();
    return d->mode && d->runloop;
}

static u32 property(MacAudio *d, u32 object, u32 selector, u32 scope)
{
    Property address = {selector, scope, 0};
    u32 value = 0, bytes = sizeof(value);
    if (d->get_property(object, &address, 0, NULL, &bytes, &value) != 0 || bytes != sizeof(value))
        return 0;
    return value;
}

static u32 default_device(MacAudio *d)
{
    return property(d, 1, 'dOut', 'glob');
}

static void returned(void *ctx, Queue queue, Buffer buffer)
{
    (void)queue;
    MacAudio *d = ctx;
    for (unsigned i = 0; i < BUFFERS; ++i) {
        if (d->buffers[i] == buffer && !(d->available & (1u << i))) {
            d->available |= 1u << i;
            d->returned += FRAMES;
            return;
        }
    }
}

static void close_queue(MacAudio *d)
{
    if (d->queue)
        d->dispose(d->queue, 1);
    d->queue = NULL;
    d->started = false;
    d->sent = d->returned = 0;
    d->control = 0;
    d->available = ALL;
    memset(d->buffers, 0, sizeof(d->buffers));
}

static bool open_queue(MacAudio *d, u64 now)
{
    d->device = default_device(d);
    if (!d->device)
        return false;
    d->device_poll = now + 250000000;
    u32 frames = property(d, d->device, 'ltnc', 'outp');
    d->hardware = (i64)frames * 1000000 / RATE;
    const StreamFormat format = {
        .rate = RATE, .format = 'lpcm', .flags = 1 | 8,
        .bytes_packet = 8, .frames_packet = 1, .bytes_frame = 8, .channels = 2, .bits = 32
    };
    if (d->new_output(&format, returned, d, d->runloop, d->mode, 0, &d->queue) != 0)
        return false;
    for (int i = 0; i < BUFFERS; ++i) {
        if (d->allocate(d->queue, FRAMES * 8, &d->buffers[i]) != 0)
            return false;
    }
    return true;
}

static bool tick(MacAudio *d, AudioOut *a, u64 now)
{
    d->run_mode(d->mode, 0, 0);
    if (now >= d->device_poll) {
        d->device_poll = now + 250000000;
        if (default_device(d) != d->device)
            return false;
    }
    unsigned control = audio_controls(a);
    bool flush = (control ^ d->control) & ~1u;
    bool changed = (control ^ d->control) & 1;
    d->control = control;
    if (flush) {
        if (d->stop(d->queue, 1) != 0)
            return false;
        d->run_mode(d->mode, 0, 0);
        d->started = false;
        d->sent = d->returned = 0;
        d->available = ALL;
    }
    if (control & 1) {
        audio_timing(a, RATE, 0);
        return !changed || !d->started || d->pause(d->queue) == 0;
    }
    if (d->started && !changed && d->available == ALL)
        audio_starved(a);
    double played = (double)d->returned;
    TimeStamp time = {0};
    if (d->started && d->current_time(d->queue, NULL, &time, NULL) == 0 &&
        (time.flags & 1) && isfinite(time.sample) && time.sample >= 0)
        played = time.sample;
    for (unsigned i = 0; i < BUFFERS; ++i) {
        if (!(d->available & (1u << i)))
            continue;
        double queued = CLAMP((double)d->sent - played, 0.0, BUFFERS * FRAMES * 2.0);
        audio_timing(a, RATE, d->hardware + (i64)(queued * 1000000 / RATE));
        Buffer b = d->buffers[i];
        audio_supply(a, b->data, FRAMES, RATE);
        b->bytes = FRAMES * 8;
        if (d->enqueue(d->queue, b, 0, NULL) != 0)
            return false;
        d->available &= ~(1u << i);
        d->sent += FRAMES;
    }
    if (!d->started || changed) {
        if (d->start(d->queue, NULL) != 0)
            return false;
        d->started = true;
    }
    return true;
}

void audio_device_run(AudioOut *a)
{
    MacAudio d = {.available = ALL};
    bool usable = load(&d);
    u64 retry = 0;
    while (audio_running(a)) {
        u64 now = now_ns();
        if (usable && !d.queue && now >= retry && !open_queue(&d, now)) {
            close_queue(&d);
            retry = now + 500000000;
        }
        if (d.queue && !tick(&d, a, now)) {
            close_queue(&d);
            retry = now + 250000000;
        }
        if (d.queue)
            audio_silent_reset(a);
        else
            audio_silent_tick(a);
        sleep_ns(2000000);
    }
    close_queue(&d);
    if (d.core)
        dlclose(d.core);
    if (d.foundation)
        dlclose(d.foundation);
    if (d.toolbox)
        dlclose(d.toolbox);
}
#endif
