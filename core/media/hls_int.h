// Shared by hls.c (playlist, order of segments, reader side) and hls_load.c (transfers).
#ifndef PIPE_HLS_INT_H
#define PIPE_HLS_INT_H
#include "hls.h"

#include <libavutil/aes.h>
#include <libavutil/mem.h>
#include <stdlib.h>

enum { HLS_FIFO = 6 * 1024 * 1024, PLAYLIST_MAX = 16 * 1024 * 1024 };
#define MS 1000000ull

struct Hls {
    Http *http;
    pthread_mutex_t lock;
    pthread_cond_t work, data;
    Thread thread;
    Cancel cancel;
    char *url, *headers;
    u32 url_gen, loaded_gen;     // which link the list came from
    bool stop, interrupt, dead, gave_up;

    HlsList list;                // only the loader changes it, under the lock
    Arena arena;
    bool ready;
    u64 loaded_at;
    bool changed;                // the last reload brought something new

    u32 seek_gen;
    i64 seek_us;
    bool seeking;
    i64 next_seq;

    u8 *fifo;
    size_t head, fill;
    bool run_open, run_end, over;    // over: nothing follows this run
    i64 run_start_us, run_disc;
    int run_map;
    char *run_map_url;               // indexes change at a reload, the address does not
    u64 trouble_since;
    int fails;
    i64 speed;

    // Loader only: the transfer in progress.
    char *job_headers;           // private copy: hls_set_url may replace `headers` at any time
    HttpResponse resp;
    u32 job_gen;
    i64 job_done, job_skip, job_bytes;
    u64 job_waited;
    bool job_checked, job_ranged;
    struct AVAES *aes;
    bool job_encrypted;
    u8 iv[16], held[16];
    int n_held;
    char *key_url;
    u8 key[16];
};

// Loader thread, without the lock.
void hls_give_up(Hls *h);     // tells the reader; comes back when new links arrive or at the end
void hls_failed(Hls *h, int status, HttpError e, u32 url_gen, bool may_vanish);
void hls_fine(Hls *h);
// One file or byte range into the fifo, from job_done on. False: broken off, or a seek came.
bool hls_load_part(Hls *h, const char *url, i64 from, i64 len, const HlsKey *key, i64 seq);
#endif
