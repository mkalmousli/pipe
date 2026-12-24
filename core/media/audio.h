// Audio output of one player. One file per platform: audio_linux.c, audio_windows.c, audio_android.c, audio_macos.c;
// audio_null.c is the silent clock they fall back to when there is no working device.
#ifndef PIPE_AUDIO_H
#define PIPE_AUDIO_H
#include "../base/base.h"

typedef struct AudioOut AudioOut;
// Fills `frames` interleaved stereo float frames; called on the audio thread, must not block. Returns the frames
// written; the rest is filled with silence and, unless the source said it is paused or at its end, counted as underrun.
typedef int (*AudioFill)(void *ctx, float *out, int frames, int rate);

// Never fails for lack of a device: then it is silent but consumes in real time. May take a while (server
// connection), so call it from a player thread. Starts paused.
AudioOut *audio_open(AudioFill fill, void *ctx);
void audio_pause(AudioOut *a, bool paused);     // any thread; stops calling fill when paused
void audio_flush(AudioOut *a);                  // any thread: drop what is queued in the device (after a seek)
int audio_rate(const AudioOut *a);              // device rate; may change after a device change: fill() is told each time
i64 audio_latency_us(const AudioOut *a);        // from fill() to the ear, current estimate
u64 audio_underruns(const AudioOut *a);
void audio_close(AudioOut *a);                  // joins its threads, at most ~100 ms

// Changes tempo and keeps the pitch (WSOLA), stereo float. rate 0.25 to 3; exactly 1 passes samples through untouched.
typedef struct Tempo Tempo;
Tempo *tempo_new(int sample_rate);
void tempo_free(Tempo *t);
void tempo_rate(Tempo *t, float rate);          // takes effect without a click
void tempo_reset(Tempo *t);                     // after a seek
void tempo_push(Tempo *t, const float *in, int frames);
int tempo_pull(Tempo *t, float *out, int max_frames);
double tempo_delay(const Tempo *t);             // input frames pushed but not yet heard in the output
#endif
