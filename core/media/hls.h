// HLS: playlists as data, and one rendition as a stream of bytes. The bytes of a run (segments between two
// discontinuities, with the init section in front) go into an ordinary TS or MP4 demuxer.
#ifndef PIPE_HLS_H
#define PIPE_HLS_H
#include "../net/http.h"

typedef struct HlsVariant {
    char *url, *audio_group;     // audio_group "" if the audio is inside
    char vcodec[32], acodec[32];
    int height, fps, bitrate;
} HlsVariant;
typedef struct HlsAudio { char *url, *group, *name; bool is_default; } HlsAudio;
typedef struct HlsMaster { HlsVariant *variants; HlsAudio *audio; int n_variants, n_audio; } HlsMaster;

typedef struct HlsKey { char *url; u8 iv[16]; bool has_iv, unsupported; } HlsKey;
typedef struct HlsMap { char *url; i64 from, len; int key; } HlsMap;  // len < 0: the whole file
typedef struct HlsSegment {
    i64 seq, disc;               // media sequence number, discontinuity number
    i64 start_us, dur_us;        // start on the playlist's own time line
    i64 from, len;
    char *url;
    int key, map;                // index or -1
} HlsSegment;
typedef struct HlsList {
    HlsSegment *seg;
    HlsKey *keys;
    HlsMap *maps;
    int n_seg, n_keys, n_maps;
    i64 target_us, total_us;
    bool ended;
} HlsList;

bool hls_is_playlist(Str text);
bool hls_is_master(Str text);
// Everything returned lives in the arena. False if the text is not such a playlist.
bool hls_parse_master(Arena *a, Str text, const char *base_url, HlsMaster *out);
bool hls_parse_list(Arena *a, Str text, const char *base_url, HlsList *out);
char *hls_resolve(Arena *a, const char *base, Str ref);

enum { HLS_RUN_END = 0, HLS_INTERRUPTED = -1, HLS_FAILED = -2, HLS_LINKS = -3 };
typedef struct Hls Hls;
typedef struct HlsInfo { bool live, needs_refresh; i64 duration_us, window_start_us, speed; } HlsInfo;
Hls *hls_open(Http *http, const char *url, const char *headers);
void hls_set_url(Hls *h, const char *url, const char *headers);
bool hls_ready(Hls *h);                      // waits for the playlist; false: failed or interrupted
void hls_seek(Hls *h, i64 us);               // the next read starts at the segment that contains us; <0: live edge
int hls_read(Hls *h, u8 *buf, int n);        // like range_read, HLS_RUN_END at a discontinuity and at the end
bool hls_next_run(Hls *h);                   // after HLS_RUN_END: false if the video is over
void hls_run(Hls *h, i64 *start_us, i64 *disc);  // where the current run starts
void hls_interrupt(Hls *h, bool on);
HlsInfo hls_info(Hls *h);
void hls_stop(Hls *h);
void hls_free(Hls *h);
#endif
