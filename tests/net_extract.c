// The extractor against the real world.
//   net_extract update DIR            download and verify the newest yt-dlp from GitHub (does not touch YouTube)
//   net_extract videos DIR RUNTIME    one search and one resolve with the bundled runtime, no update check
#include "../core/extract/manager.h"
#include <stdio.h>
#include <stdlib.h>

static void wake(PipeHost *h) { (void)h; }

static int update(const char *dir)
{
    Http *http = http_new(NULL);
    Cancel cancel = {0};
    XDownload d = {.http = http, .cancel = &cancel, .feed = &x_public_feed, .root = dir, .floor = "2020.01.01"};
    XLock lock = {0};
    u64 t = now_ns();
    bool locked = xu_lock(&lock, dir);
    (void)xu_download(&d);
    printf("%.2f s: version \"%s\", problem \"%s\"\n", (double)(now_ns() - t) / 1e9, d.candidate, d.problem ? d.problem : "");
    xl_drop(&lock);
    http_free(http);
    return !locked || d.problem || !*d.candidate;
}

static int videos(const char *dir, const char *runtime)
{
    Arena a = {0};
    PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .runtime_dir = runtime, .exec_dir = runtime, .wake = wake,
                     .data_dir = arena_fmt(&a, "%s/data", dir), .cache_dir = arena_fmt(&a, "%s/cache", dir)};
    XStore s = {.checked = wall_s()};
    int bad = !dir_make(arena_fmt(&a, "%s/extractor", host.data_dir)) || !xu_save(arena_fmt(&a, "%s/extractor", host.data_dir), &s);
    Http *http = http_new(NULL);
    Extract *x = extract_new(&host, http);
    for (int i = 0; i < 2 && !bad; i++) {
        u64 t = now_ns();
        (void)extract_ask(x, i ? X_RESOLVE : X_SEARCH, i ? "https://www.youtube.com/watch?v=aqz-KE-bpKQ" : "big buck bunny", 0);
        for (bool final = false; !final;) {
            XResult *r = extract_poll(x);
            if (!r) { sleep_ns(2000000); continue; }
            final = r->final;
            bad |= r->error != XE_NONE;
            printf("%.2f s: %s, error %d \"%.*s\", %d items, %d streams, %d captions, \"%.*s\", final %d\n", (double)(now_ns() - t) / 1e9,
                   i ? "resolve" : "search (with the start)", (int)r->error, (int)r->message.n, r->message.p, r->n_items, r->n_streams,
                   r->n_captions, (int)(i ? r->video.title.n : r->n_items ? r->items[0].title.n : 0),
                   i ? r->video.title.p : r->n_items ? r->items[0].title.p : "", final);
            xresult_free(r);
        }
    }
    printf("yt-dlp %s\n", extract_status(x).version);
    extract_free(x);
    http_free(http);
    arena_free(&a);
    return bad;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "update")) return update(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "videos")) return videos(argv[2], argv[3]);
    fprintf(stderr, "usage: net_extract update DIR | videos DIR RUNTIME\n");
    return 2;
}
