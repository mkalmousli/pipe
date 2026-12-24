// State of the range reader; private to range.c.
#ifndef PIPE_RANGE_INT_H
#define PIPE_RANGE_INT_H
#include "range.h"

enum { BORDER = 16 * 1024 };       // how exactly the border of a dying link is looked for
enum { BLOCK = 512 * 1024, MIN_SLOTS = 8, MAX_SLOTS = 128, WORKERS = 2 };
typedef struct Slot {
    i64 block;               // -1: empty
    u8 *data;                // BLOCK bytes, allocated at first use
    int filled;
    int owner;               // worker that is filling it, -1: none. Only the owner writes data[filled..].
    bool full;               // nothing more to come; the last block may be shorter
    u64 used;
} Slot;

typedef struct Worker {
    Range *r;
    Thread thread;
    Cancel cancel;
    HttpResponse resp;
    bool busy, checked, refused;
    i64 start, asked, pos, end;  // first byte asked for, end of the request, next byte expected, first byte not wanted any more
    i64 skip;                // bytes to throw away because the server ignored the Range header
    u32 url_gen;
} Worker;

struct Range {
    Http *http;
    pthread_mutex_t lock;
    pthread_cond_t work, data;
    char *url, *headers;
    u32 url_gen;
    bool stop, interrupt, dead;  // dead: the link refuses requests
    bool plain;              // the server ignores ranges: one endless request, held back while the cache is full
    i64 size, reader;        // reader: where the last read was
    // A dying link often refuses only what lies behind some byte. While `dead`, requests that end at `bad` are known
    // to be refused, and those up to `limit` are tried; the two close in on the border by halving.
    i64 bad, limit;
    Slot slots[MAX_SLOTS];
    int n_slots;
    u64 tick;
    u64 trouble_since, retry_at;  // 0: everything is fine
    int fails;
    u64 received, requests;
    int active;
    u64 meter_from, meter_ns, meter_bytes;
    i64 speed;
    Worker workers[WORKERS];
};
#endif
