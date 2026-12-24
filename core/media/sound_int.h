// Shared by sound.c (decoder thread, control) and sound_clock.c (ring, device callback, clock).
#ifndef PIPE_SOUND_INT_H
#define PIPE_SOUND_INT_H
#include "audio.h"
#include "sound.h"

#include <libswresample/swresample.h>
#include <math.h>
#include <stdlib.h>

enum { RING_FRAMES = 1 << 16, MARKS = 256, ANCHORS = 128 };
typedef struct Mark { u64 frame; double us, step; } Mark;    // from this ring frame on: position, us per frame
typedef struct Anchor { u64 at_ns; double us, step_ns, len_ns; } Anchor;  // heard from at_ns on, for len_ns

struct Sound {
    pthread_mutex_t lock;
    pthread_cond_t space;
    Thread thread;
    AudioOut *out;                // set once by the thread
    void (*wake)(void *);
    void *ctx;
    bool stop, failed;

    Demux *source;                // wanted; `current` belongs to the thread
    u32 source_gen;
    bool has_source;
    i64 seek_us;
    u32 gen, seen_gen;            // seen_gen: the thread works for this one
    bool run;
    bool device_on;               // these two only by sound_run()
    u64 idle_since;
    float volume, rate, gain;     // gain moves towards volume, or 0 when stopped

    float *ring;                  // RING_FRAMES stereo frames
    u64 written, taken;           // frames ever
    Mark marks[MARKS];
    u32 n_marks, first_mark;
    int ring_rate, device_rate;
    bool drained;                 // the decoder has nothing more for this generation
    bool starving, reseek;
    double tail_us;               // position after the last taken frame
    bool tail_known;

    Anchor anchors[ANCHORS];
    u32 n_anchors;                // ever; the last ANCHORS are kept
    u64 underruns;
    char codec_name[16];

    // Thread only:
    Demux *current;
    u32 current_gen;
    AVCodecContext *dec;
    Codec *codec;
    SwrContext *swr;
    struct { int format, rate, channels; } swr_in;
    Tempo *tempo;
    float tempo_now;
    double next_us;               // position of the next sample that goes into the tempo changer
    bool next_known, fresh;       // fresh: the next sample must start exactly at next_us
};

int sound_fill(void *ctx, float *out, int frames, int rate);      // the device callback
void sound_reset_clock(Sound *s, i64 us);                         // with the lock: empties ring and clock
int sound_ring_free(Sound *s);                                    // with the lock
void sound_ring_put(Sound *s, const float *p, int frames, double us, double step);   // with the lock; must fit
#endif
