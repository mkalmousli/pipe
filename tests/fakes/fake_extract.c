// Stands in for core/extract: sixty invented videos, answers after a short delay, no process, no network.
// A search for "offline", "nothing" or "broken" shows how the interface deals with that.
#include <stdlib.h>

#include "../../core/extract/extract.h"

#define FAKE_DELAY_NS UINT64_C(150000000)
enum { FAKE_VIDEOS = 60, FAKE_PAGE = 24, FAKE_QUEUE = 64 };

static const char *const fake_titles[] = {
    "How a tidal power station really works", "Bread without kneading: 24 hours in three minutes",
    "The quietest room in the world, and what it does to you", "Restoring a 1934 lathe, part 3",
    "Night train across the Carpathians", "Why bridges sing in the wind", "One pot, five vegetables, dinner",
    "Mapping the sea floor with sound", "A walk through Kyoto in the rain (4K, no talking)",
    "The mathematics of a perfect pancake", "Building a timber frame cabin alone", "What happens inside a glacier",
    "Live: harbour camera, Gothenburg", "Learning the cello at 52: one year later", "Every element, ranked by smell",
    "The last lighthouse keeper of the northern coast and the signal he heard in 1962, told by his daughter",
    "Sharpening knives, properly", "Deep field: ten days of the same dark patch of sky", "Fixing a radio nobody can fix",
    "String quartet in an empty swimming hall"};
static const char *const fake_channels[] = {"Undercurrent", "Slow Kitchen", "Workshop 12", "Northbound", "Field Notes",
                                            "Halldór Films", "Plain Science", "東京散歩"};

typedef struct FakeJob { u64 ticket, due; XKind kind; char *query; int offset; } FakeJob;
struct Extract {
    PipeHost *host;
    FakeJob jobs[FAKE_QUEUE];
    int n;
    u64 last;
    Thread thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    bool stop;
    atomic_bool stopped;
};

static void *fake_clock(void *arg)   // only wakes the window when an answer is due
{
    Extract *x = arg;
    pthread_mutex_lock(&x->lock);
    while (!x->stop) {
        u64 now = now_ns(), next = UINT64_MAX;
        for (int i = 0; i < x->n; i++)
            next = MIN(next, x->jobs[i].due > now ? x->jobs[i].due - now : 0);
        if (next == 0) {
            x->host->wake(x->host);
            next = 5000000;
        }
        cond_wait_ns(&x->wake, &x->lock, MIN(next, UINT64_C(1000000000)));
    }
    pthread_mutex_unlock(&x->lock);
    atomic_store(&x->stopped, true);
    return NULL;
}

Extract *extract_new(PipeHost *host, Http *http)
{
    (void)http;
    Extract *x = NEW(Extract);
    x->host = host;
    pthread_mutex_init(&x->lock, NULL);
    cond_init(&x->wake);
    atomic_init(&x->stopped, false);
    if (!thread_start(&x->thread, "fake", fake_clock, x))
        atomic_store(&x->stopped, true);
    return x;
}

void extract_shutdown(Extract *x)
{
    pthread_mutex_lock(&x->lock);
    x->stop = true;
    pthread_cond_signal(&x->wake);
    pthread_mutex_unlock(&x->lock);
}

bool extract_stopped(const Extract *x) { return atomic_load(&x->stopped); }
bool extract_idle(const Extract *x) { return !x->n; }

void extract_free(Extract *x)
{
    extract_shutdown(x);
    thread_join(&x->thread);
    for (int i = 0; i < x->n; i++)
        free(x->jobs[i].query);
    pthread_cond_destroy(&x->wake);
    pthread_mutex_destroy(&x->lock);
    free(x);
}

u64 extract_ask(Extract *x, XKind kind, const char *query, int offset)
{
    pthread_mutex_lock(&x->lock);
    u64 ticket = 0;
    if (x->n < FAKE_QUEUE) {
        ticket = ++x->last;
        x->jobs[x->n++] = (FakeJob){ticket, now_ns() + FAKE_DELAY_NS, kind, xstrdup(query), offset};
        pthread_cond_signal(&x->wake);
    }
    pthread_mutex_unlock(&x->lock);
    return ticket;
}

static void fake_drop(Extract *x, int i)
{
    free(x->jobs[i].query);
    x->n--;
    memmove(x->jobs + i, x->jobs + i + 1, (size_t)(x->n - i) * sizeof *x->jobs);
}

void extract_cancel(Extract *x, u64 ticket)
{
    pthread_mutex_lock(&x->lock);
    for (int i = 0; i < x->n; i++)
        if (x->jobs[i].ticket == ticket)
            fake_drop(x, i--);
    pthread_mutex_unlock(&x->lock);
}

static XVideo fake_video(Arena *a, int i)
{
    i = (i % FAKE_VIDEOS + FAKE_VIDEOS) % FAKE_VIDEOS;
    int t = i % COUNT(fake_titles), c = (i * 5 + i / 8) % COUNT(fake_channels);
    XVideo v = {.id = str(arena_fmt(a, "fake%02d", i)), .url = str(arena_fmt(a, "https://video.invalid/watch/%d", i)),
                .title = str(i < COUNT(fake_titles) ? fake_titles[t] : arena_fmt(a, "%s, no. %d", fake_titles[t], i / COUNT(fake_titles) + 1)),
                .channel = str(fake_channels[c]), .channel_url = str(arena_fmt(a, "https://video.invalid/channel/%d", c)),
                .thumb = str(arena_fmt(a, "https://video.invalid/thumb/%d.png", i)),
                .published = str(arena_fmt(a, "%d days ago", i % 26 + 2)), .duration_s = 95 + (i * 7919) % 5200,
                .views = (i64)(i * 7 + 3) * (i % 3 ? 1370 : 91234)};
    v.live = t == 12;
    if (v.live)
        v.duration_s = -1;
    return v;
}

static void fake_list(XResult *r, const char *query, int offset)
{
    u32 seed = 7;
    for (const char *p = query; *p; p++)
        seed = seed * 31 + (u8)*p;
    int left = strstr(query, "nothing") ? 0 : FAKE_VIDEOS - offset;
    r->n_items = CLAMP(left, 0, FAKE_PAGE);
    r->more = left > FAKE_PAGE;
    r->items = arena_alloc(&r->arena, (size_t)(r->n_items + 1) * sizeof *r->items);
    for (int i = 0; i < r->n_items; i++)
        r->items[i] = fake_video(&r->arena, (int)(seed % FAKE_VIDEOS) + (offset + i) * 7);
}

static void fake_resolve(XResult *r, const char *url)
{
    const char *slash = strrchr(url, '/');
    i64 n = 0;
    if (!slash || !str_i64(str(slash + 1), &n))
        n = 3;
    r->video = fake_video(&r->arena, (int)(n % FAKE_VIDEOS));
    r->description = S("A slow look at something you pass every day.\n\n0:00 Beginning\n2:10 The machine room\n7:45 What went "
                       "wrong in 1987\n12:30 Questions\n\nFilmed over three weeks in spring. Thanks to everybody who opened a "
                       "door for us, and to the night shift for the coffee.\nMusic: string quartet no. 2.");
    static const int heights[] = {2160, 1440, 1080, 720, 480, 360};
    r->n_streams = COUNT(heights);
    r->streams = arena_alloc(&r->arena, sizeof(PipeStream) * COUNT(heights));
    for (int i = 0; i < COUNT(heights); i++)
        r->streams[i] = (PipeStream){.size = sizeof(PipeStream), .id = "fake", .url = "https://video.invalid/stream", .headers = "",
                                     .vcodec = "av01", .acodec = "opus", .height = heights[i], .fps = 24};
    static const XChapter chapters[] = {{0, {"Beginning", 9}}, {130, {"The machine room", 16}}, {465, {"What went wrong in 1987", 23}}, {750, {"Questions", 9}}};
    r->n_chapters = COUNT(chapters);
    r->chapters = arena_alloc(&r->arena, sizeof chapters);
    memcpy(r->chapters, chapters, sizeof chapters);
    r->n_captions = 2;
    r->captions = arena_alloc(&r->arena, 2 * sizeof(XCaption));
    r->captions[0] = (XCaption){S("en"), S("English"), S("https://video.invalid/en.vtt"), false};
    r->captions[1] = (XCaption){S("de"), S("Deutsch"), S("https://video.invalid/de.vtt"), true};
}

static void fake_comments(XResult *r, int offset)
{
    static const char *const texts[] = {
        "I worked at a place like this for eleven years. This is the first film that gets the noise right.",
        "4:12 is where it clicked for me.", "Came for the machine, stayed for the coffee.",
        ("Could you do one about canal locks? There is a flight of nine near where I live and nobody seems to know who built "
        "them or why they are that narrow. The museum has two drawings and a bill for beer."),
        "Danke für die Untertitel!"};
    static const char *const names[] = {"Marit", "old_fitter", "Ines K.", "Tomasz", "Jule"};
    r->n_comments = 10;
    r->more = offset < 20;
    r->comments = arena_alloc(&r->arena, 10 * sizeof(XComment));
    for (int i = 0; i < 10; i++)
        r->comments[i] = (XComment){str(names[i % 5]), str(texts[(i + offset / 10) % 5]), S("3 weeks ago"), (i * 37) % 900};
}

XResult *extract_poll(Extract *x)
{
    XResult *r = NULL;
    u64 now = now_ns();
    pthread_mutex_lock(&x->lock);
    for (int i = 0; i < x->n && !r; i++) {
        FakeJob *j = &x->jobs[i];
        if (j->due > now)
            continue;
        r = NEW(XResult);
        *r = (XResult){.ticket = j->ticket, .kind = j->kind, .final = true};
        if (strstr(j->query, "offline")) {
            r->error = XE_OFFLINE;
        } else if (strstr(j->query, "broken")) {
            r->error = XE_BROKEN;
        } else if (j->kind == X_RESOLVE) {
            fake_resolve(r, j->query);
        } else if (j->kind == X_EXTRA) {
            r->skips = arena_alloc(&r->arena, 2 * sizeof(XSkip));
            r->skips[r->n_skips++] = (XSkip){200000, 230000, 1};
            r->skips[r->n_skips++] = (XSkip){300000, 320000, 3};
            r->likes = 48211;
            r->dislikes = 913;
        } else if (j->kind == X_SUGGEST) {
            static const char *const known[] = {"lofi hip hop", "lofi house", "lofi hip hop radio", "lofi guitar"};
            const char *typed = strchr(j->query, '\t');
            r->words = arena_alloc(&r->arena, sizeof(Str) * COUNT(known));
            for (int k = 0; typed && k < COUNT(known); k++)
                if (!strncmp(known[k], typed + 1, strlen(typed + 1)))
                    r->words[r->n_words++] = str(known[k]);
        } else if (j->kind == X_COMMENTS) {
            fake_comments(r, j->offset);
        } else {
            fake_list(r, j->query, j->offset);
        }
        fake_drop(x, i);
    }
    pthread_mutex_unlock(&x->lock);
    return r;
}

void xresult_free(XResult *r)
{
    arena_free(&r->arena);
    free(r);
}

XStatus extract_status(const Extract *x)
{
    (void)x;
    return (XStatus){.version = "2026.12.22 (fake)", .checked_at = wall_s() - 1800, .updated_at = wall_s() - 90000, .ready = true};
}

void extract_check_now(Extract *x) { (void)x; }
