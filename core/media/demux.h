// One opened stream: network, container, and queues of packets on the player's time line. Runs its own thread,
// reads ahead, and can jump. Shared by a video and an audio decoder, therefore counted.
#ifndef PIPE_DEMUX_H
#define PIPE_DEMUX_H
#include "../../abi/pipe_abi.h"
#include "../net/http.h"

#include <libavcodec/avcodec.h>

// A private copy of a PipeStream. HLS master playlists are expanded into several of these.
typedef struct StreamInfo {
    char *id, *url, *headers;
    char vcodec[32], acodec[32];     // "" no such track; both "" : unknown, look into the file
    int height, fps, bitrate;
    i64 bytes;
    bool hls;
    char *audio_group;               // HLS: id prefix of the matching audio streams, "" if there are none
} StreamInfo;
static inline bool info_video(const StreamInfo *s) { return s->vcodec[0] || !s->acodec[0]; }
static inline bool info_audio(const StreamInfo *s) { return s->acodec[0] || !s->vcodec[0]; }
void info_copy(StreamInfo *to, const StreamInfo *from);
void info_free(StreamInfo *s);

// HLS timestamps start anywhere and jump at discontinuities. All renditions of one video share this table, so
// their packets land on the same time line. NULL-safe owner: the player.
enum { TIME_MAP = 32 };
typedef struct TimeMap {
    pthread_mutex_t lock;
    struct { i64 disc, offset; bool set; } e[TIME_MAP];
} TimeMap;

typedef enum { TRACK_VIDEO, TRACK_AUDIO, TRACKS } Track;

// What a decoder must be opened with. Changes within a queue at HLS discontinuities and when sources change.
typedef struct Codec {
    atomic_int refs;
    AVCodecParameters *par;
    AVRational time_base;
    int fps;
} Codec;
void codec_unref(Codec *c);

typedef struct Packet {
    AVPacket *pkt;                   // owned
    Codec *codec;                    // counted
    i64 pts, dts, dur;               // microseconds on the time line; pkt->pts is overwritten with pts
    bool key;
} Packet;
void packet_drop(Packet *p);

typedef struct Demux Demux;
typedef struct DemuxConfig {
    Http *http;
    const StreamInfo *info;          // copied
    TimeMap *times;                  // must outlive the demuxer
    bool video, audio;               // which tracks to deliver, if they exist
    bool alone;                      // the only source of this player: its own start time is time 0
    i64 start_us;
    u32 gen;
    void (*wake)(void *ctx);         // something changed; must not call back into the demuxer
    void *ctx;
} DemuxConfig;
typedef struct DemuxInfo {
    bool open, failed, is_hls_master, live, needs_refresh;
    bool has[TRACKS], eof[TRACKS], full;
    i64 duration_us, window_us, speed;
    i64 end_us[TRACKS];              // end of the last queued packet, INT64_MIN if none since the seek
    int queued[TRACKS];
    char error[160];
} DemuxInfo;

Demux *demux_open(const DemuxConfig *c);          // one reference
Demux *demux_ref(Demux *d);
void demux_unref(Demux *d);                       // the last one stops and joins: not from the main thread
void demux_stop(Demux *d);                        // any thread, at once
void demux_seek(Demux *d, i64 us, u32 gen);       // any thread, at once; packets of older generations vanish
void demux_set_url(Demux *d, const StreamInfo *s);
void demux_want(Demux *d, Track t, bool on);      // stops or resumes queueing one track
void demux_kick(Demux *d);                        // lets a waiting demux_get return early
// 1: *out is yours; 0: nothing within the time; -1: end of the track (or it does not exist, or failure).
// Packets of another generation than `gen` are never returned.
int demux_get(Demux *d, Track t, u32 gen, u64 wait_ns, Packet *out);
// Throws away everything before the last keyframe that starts at or before `us`. False if there is none.
bool demux_skip_to_key(Demux *d, Track t, i64 us);
DemuxInfo demux_info(Demux *d);
const StreamInfo *demux_stream(const Demux *d);   // urls inside are the first ones
#endif
