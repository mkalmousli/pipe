// The range reader: right bytes from everywhere, links that die at any byte and are exchanged, broken connections.
#include "fakes/media.h"
#include "../core/media/range.h"

enum { SIZE = 6 * 1000 * 1000 + 123 };
static u8 expected(i64 at) { return (u8)((u64)at * 2654435761u >> 13); }

static void read_check(Range *r, i64 at, int n)
{
    static u8 buf[70000];
    while (n > 0) {
        int got = range_read(r, at, buf, MIN(n, (int)sizeof buf));
        CHECK(got > 0);
        for (int i = 0; i < got; i++) CHECK(buf[i] == expected(at + i));
        at += got, n -= got;
    }
}

typedef struct Refresher { Range *r; const char *url; Thread t; atomic_int done, go; } Refresher;
static void *refresh_main(void *arg)
{
    Refresher *f = arg;
    while (!range_info(f->r).needs_refresh) usleep(2000);
    for (int i = 0; i < 10000 && !atomic_load(&f->go); i++) usleep(2000);   // the extractor needs a while
    range_set_url(f->r, f->url, "");
    atomic_store(&f->done, 1);
    return NULL;
}

int main(void)
{
    static Site site;
    char old[64], good[64];
    buf_add(&site.file[0], "", 0);
    site.file[0].p = xrealloc(site.file[0].p, site.file[0].cap = SIZE + 1);
    site.file[0].n = SIZE;
    for (int i = 0; i < SIZE; i++) site.file[0].p[i] = (char)expected(i);
    site_start(&site);
    snprintf(old, sizeof old, "http://127.0.0.1:%d/0?old", site.port);
    snprintf(good, sizeof good, "http://127.0.0.1:%d/0", site.port);
    Http *http = http_new(NULL);

    Range *r = range_open(http, good, "", 4 << 20);
    CHECK(range_size(r) == SIZE);
    u32 seed = 1;
    for (int i = 0; i < 60; i++) {
        seed = seed * 1103515245 + 12345;
        i64 at = (seed >> 4) % SIZE;
        read_check(r, at, (int)MIN(SIZE - at, 30000));
    }
    u8 b;
    CHECK(range_read(r, SIZE, &b, 1) == RANGE_EOF);
    range_free(r);

    // The link dies at arbitrary bytes, in the middle of answers and blocks; reading goes on with the new one.
    static const i64 DEATH[] = {0, 1, 100000, 524288, 524289, 3000001, SIZE - 1};
    for (int i = 0; i < COUNT(DEATH); i++) {
        atomic_store(&site.old_until, DEATH[i]);
        Refresher f = {.r = range_open(http, old, "", 4 << 20), .url = good};
        CHECK(thread_start(&f.t, "refresh", refresh_main, &f));
        // What is there is read without waiting for the new link, which only comes afterwards. Far into the file the
        // reader may need it earlier.
        if (DEATH[i] > 3 << 20) atomic_store(&f.go, 1);
        read_check(f.r, 0, (int)DEATH[i]);
        if (DEATH[i] > 100) CHECK(!atomic_load(&f.done) || DEATH[i] > 3 << 20);
        atomic_store(&f.go, 1);
        read_check(f.r, DEATH[i], (int)(SIZE - DEATH[i]));
        thread_join(&f.t);
        CHECK(!range_info(f.r).needs_refresh);
        range_free(f.r);
    }

    // A server that refuses every request reaching behind the border: nearly all before it still comes.
    atomic_store(&site.strict, true);
    atomic_store(&site.old_until, 3000001);
    r = range_open(http, old, "", 4 << 20);
    read_check(r, 0, 3000001 - 2 * 65536);
    CHECK(range_info(r).needs_refresh && atomic_load(&site.refused) < 60);
    range_free(r);

    // A reader that waits for new links can be stopped at once.
    atomic_store(&site.old_until, 0);
    r = range_open(http, old, "", 4 << 20);
    usleep(100000);
    range_interrupt(r, true);
    CHECK(range_read(r, 0, &b, 1) == RANGE_INTERRUPTED);
    u64 t = now_ns();
    range_free(r);
    CHECK(now_ns() - t < 200000000);
    http_free(http);
    site_stop(&site);
    puts("range: ok");
}
