// Shared by demux.c (thread, queues) and demux_open.c (containers and their IO).
#ifndef PIPE_DEMUX_INT_H
#define PIPE_DEMUX_INT_H
#include "demux.h"
#include "hls.h"
#include "range.h"

#include <libavformat/avformat.h>
#include <stdlib.h>

typedef struct Queue {
    Packet *p;                   // ring
    int cap, head, n;
    size_t bytes;
    i64 end;
    bool eof, want;
} Queue;

struct Demux {
    atomic_int refs;
    DemuxConfig cfg;
    StreamInfo info;
    Thread thread;
    pthread_mutex_t lock;
    pthread_cond_t space, data;
    Queue q[TRACKS];
    bool stop, open, failed, master, has[TRACKS];
    u32 want_gen, gen;           // asked for, and what the thread is working on
    i64 want_us;
    i64 duration;
    char error[160];
    size_t max_bytes;

    Range *range;                // one of these two exists from the start to the end
    Hls *hls;

    // Demuxer thread only:
    AVFormatContext *fmt;
    AVIOContext *io;
    i64 pos;
    int last_error;              // why the last read returned nothing (RANGE_*, HLS_*)
    int index[TRACKS];
    Codec *codec[TRACKS];
    i64 offset;                  // time line = timestamp - offset
    bool offset_known;
};

// 0, or a negative AVERROR. AVERROR_EXIT: interrupted by a seek or the end.
int demux_open_format(Demux *d);
void demux_close_format(Demux *d);
int demux_seek_format(Demux *d, i64 us);
// First timestamp of an HLS run: finds the offset, preferably the one other renditions already use.
void demux_map_time(Demux *d, i64 ts_us);
#endif
