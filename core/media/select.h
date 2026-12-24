// Which streams to play: pure decisions, no state.
#ifndef PIPE_SELECT_H
#define PIPE_SELECT_H
#include "demux.h"

enum { KIND_UNKNOWN, KIND_H264, KIND_VP9, KIND_AV1, KIND_HEVC, KIND_OTHER, KINDS };
typedef struct Limits {
    int max_height, screen_height;   // 0: automatic, unknown; max_height -1: only the sound
    int kind_height[KINDS];          // what this machine turned out to manage, INT_MAX at first, 0: nothing
    i64 bitrate;                     // what the network turned out to manage, 0: unknown
} Limits;
int stream_kind(const char *vcodec);
int select_video(const StreamInfo *s, int n, const Limits *l);              // index or -1
// The sound for that video (-1: none): the video stream itself, or another one. -1: there is no sound.
int select_audio(const StreamInfo *s, int n, int video);
#endif
