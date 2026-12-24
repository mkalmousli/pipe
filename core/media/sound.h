// The sound of one player and its clock: decodes, resamples, changes the tempo, feeds the audio device, and knows
// which moment of the video is being heard. Without a sound track it is a silent clock.
#ifndef PIPE_SOUND_H
#define PIPE_SOUND_H
#include "demux.h"

typedef struct Sound Sound;
typedef struct SoundInfo {
    bool ready;              // enough decoded to start, or nothing to wait for
    bool starving;           // playing, but the data ran out
    bool silent_end;         // the track is over (or there is none); the clock runs on without it
    bool failed;             // no thread to be had
    bool reseek;             // the device changed its rate: seek to the current position once
    i64 end_us;              // end of the decoded sound, INT64_MIN if there is none
    u64 underruns;
    char codec[16];
} SoundInfo;

Sound *sound_new(float volume, float rate, void (*wake)(void *ctx), void *ctx);
void sound_stop(Sound *s);                    // any thread, at once
void sound_free(Sound *s);                    // joins
// Everything below: any thread, never blocks for long.
void sound_source(Sound *s, Demux *d);        // takes a reference; goes on at the same sample. NULL: no sound
void sound_seek(Sound *s, i64 us, u32 gen);   // after demux_seek; us < 0: start wherever the data starts
// The clock moves only while this is on. One thread only, and again and again: the device may open late, and it is
// switched off only after a while, so that short stops cost nothing.
void sound_run(Sound *s, bool run);
void sound_volume(Sound *s, float v);
void sound_rate(Sound *s, float r);
i64 sound_clock(Sound *s, u64 at_ns);         // position heard at that time; -1: not known yet (us < 0 above)
void sound_set_start(Sound *s, i64 us);       // no sound track after a seek to < 0: the first picture sets the time
SoundInfo sound_info(Sound *s);
#endif
