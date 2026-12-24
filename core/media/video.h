// The picture side of one opened stream: a thread that decodes ahead into a short queue, from which the GL
// thread takes the picture that belongs to a moment. During a quality change two of these exist side by side.
#ifndef PIPE_VIDEO_H
#define PIPE_VIDEO_H
#include "vdec.h"

typedef struct Video Video;
typedef struct VideoConfig {
    Demux *demux;                    // a reference is taken
    i64 start_us;                    // pictures that end before it are not shown; < 0: show the first there is
    u32 gen;
    bool allow_hardware;
    void (*wake)(void *ctx);
    i64 (*clock)(void *ctx);         // position heard now, -1 while it stands still: then nothing is late
    void *ctx;
} VideoConfig;
typedef struct VideoInfo {
    bool ready;                      // a picture of this generation is there or was shown
    bool starving;                   // the queue is empty for lack of data
    bool ended;                      // the track is over, end_us is final
    bool failed, hardware;           // failed: cannot decode this
    u64 decoded, late;               // late: decoded or left out too late to be shown
    i64 end_us, first_us;            // end of the last picture; first picture since the seek; INT64_MIN: none
    int width, height, fps;
    char codec[16];
} VideoInfo;
Video *video_new(const VideoConfig *c);
void video_stop(Video *v);           // any thread, at once
void video_free(Video *v);           // joins
void video_seek(Video *v, i64 us, u32 gen);     // after demux_seek
// The newest picture that starts at or before `us` and was not taken yet; the first after a seek is always given.
// *skipped counts the ones left out. False: nothing new.
bool video_take(Video *v, i64 us, VFrame *out, int *skipped);
bool video_covers(Video *v, i64 us); // has a picture for this moment, or an earlier one waiting
VideoInfo video_info(Video *v);
Demux *video_demux(Video *v);
#endif
