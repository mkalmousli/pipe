// Random access to one remote file: a bounded block cache filled by two parallel range requests that run
// ahead of the reader. The link can be exchanged at any moment; reading goes on at the same byte.
#ifndef PIPE_RANGE_H
#define PIPE_RANGE_H
#include "../net/http.h"

enum { RANGE_EOF = 0, RANGE_INTERRUPTED = -1, RANGE_NETWORK = -2, RANGE_LINKS = -3 };
typedef struct Range Range;
typedef struct RangeInfo {
    i64 size;                // -1 while unknown
    i64 speed;               // bytes per second while requests were running, 0 unknown
    bool needs_refresh;      // the server refuses the link; waiting for range_set_url
    u64 requests, received;
} RangeInfo;

Range *range_open(Http *http, const char *url, const char *headers, size_t cache_bytes);  // copies the strings
void range_set_url(Range *r, const char *url, const char *headers);
// Blocks until at least one byte is there. Returns the count, RANGE_EOF, or a negative reason.
int range_read(Range *r, i64 pos, u8 *buf, int n);
i64 range_size(Range *r);                   // waits for the first answer; -1 if the server does not say
void range_interrupt(Range *r, bool on);    // while on, waiting reads return RANGE_INTERRUPTED at once
RangeInfo range_info(Range *r);
void range_stop(Range *r);                  // any thread, returns at once; reads fail from now on
void range_free(Range *r);                  // joins the threads, at most ~100 ms after range_stop
#endif
