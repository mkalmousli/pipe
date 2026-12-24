// Shared by player.c (operations, called by the UI), control.c (the thread that keeps a player going),
// streams.c (lists of streams) and picture.c (what texture() does).
#ifndef PIPE_PLAYER_INT_H
#define PIPE_PLAYER_INT_H
#include "player.h"
#include "select.h"
#include "sound.h"
#include "texture.h"
#include "video.h"

typedef struct StreamList { StreamInfo *s; int n; } StreamList;
StreamList streams_copy(const PipeStream *s, int n);
void streams_free(StreamList *l);
// Replaces HLS master playlists by the variants in them. Blocks on the network.
void streams_expand(StreamList *l, Http *http, Cancel *cancel);
int streams_find(const StreamList *l, const char *id);

// Threads: the main thread runs the operations and the GL side, `control` does everything that may take time.
typedef struct Player {
    struct Player *next_player;      // registry
    Thread control;
    atomic_bool done;                // control has ended; only the join is left

    PipeHost *host;
    Http *http;
    Cancel cancel;
    atomic_bool closing;
    Sound *sound;                    // lives as long as the control thread
    atomic_bool running;             // the clock moves

    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool poked;
    // Wishes of the UI:
    bool paused, seek_wanted, fresh_wanted;
    i64 seek_us;
    int max_height;
    float volume, rate;
    StreamList fresh;
    // Results for the UI:
    PipePlayerState status;
    bool seeking;                    // report seek_us as the position
    Video *video, *next;             // next: better or lighter, takes over when it has caught up
    bool promoted;
    u64 texture_at;                  // last call of texture()

    // Main thread:
    Textures *textures;
    VFrame shown, before;            // `before` may still be read by the GPU
    PipeTexture picture;
    bool have_picture, upload_again;
    u64 vsync_at, vsync_ns;
    atomic_uint_fast64_t frames_shown, frames_skipped;

    // Control thread:
    StreamList streams;
    Limits limits;
    TimeMap times;
    int screen_height;
    i64 duration;                    // as told by the opener
    Demux *vd, *ad, *next_vd, *next_ad;  // references; ad == vd if the sound is in the video stream
    u32 gen;
    bool gate, stalled, ended, failed, opened, allow_hardware;
    u64 seek_started, stable_since, checked_at, stepped_at;
    u64 late_seen, decoded_seen;     // of the current video at the last check
    u64 late_before;                 // late pictures of the videos that are gone
    int stalls;
    char error[160];
} Player;

void player_wake(void *p);           // wakes the control thread
i64 player_clock(void *p);           // for the decoders: -1 while standing still
void *control_main(void *p);
int picture_take(Player *p, u64 now, PipeTexture *out);
void picture_free(Player *p);
// With the lock: lets `next` take over if it has a picture for that moment.
bool picture_promote(Player *p, i64 us);
#endif
