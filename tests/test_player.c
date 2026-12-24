// The player end to end, driven only through PipePlayerOps: exact seeks, sound against picture, a link exchange
// while playing, quick opening and closing. GL and the audio device are replaced by ones that look at the data.
#include "fakes/media.h"
#include "../core/media/audio.h"

#include <math.h>

// The kit's FFmpeg is not instrumented: TSan does not see the atomics it hands pictures between its own threads
// with. Only races with a frame inside FFmpeg are left out, ours are reported.
const char *__tsan_default_suppressions(void);
const char *__tsan_default_suppressions(void)
{
    return "race:^av_\nrace:^avcodec_\nrace:^ff_\nrace:h264_*.c\nrace:pthread_frame.c\nrace:pthread_slice.c\nrace:buffer.c\n";
}

// ---- an audio device that runs 0.3 % too fast, 30 ms behind, and notes when beeps are heard ----
enum { RATE = 48000, LATENCY_US = 30000, MAX_BEEPS = 64 };
struct AudioOut {
    AudioFill fill;
    void *ctx;
    Thread t;
    atomic_bool stop, paused;
    u64 underruns;
};
static pthread_mutex_t beep_lock = PTHREAD_MUTEX_INITIALIZER;
static u64 beeps[MAX_BEEPS];
static int n_beeps;

// Phones: the device needs a moment to start, then takes everything its large buffer holds, then 40 ms at a time.
static atomic_bool phone;
static void phone_main(AudioOut *a)
{
    static float s[2 * 1920];
    for (bool off = true; !atomic_load(&a->stop);) {
        if (atomic_load(&a->paused)) {
            off = true;
            sleep_ns(2000000);
            continue;
        }
        if (off) sleep_ns(120000000);
        for (int i = 0; i < (off ? 4 : 1); i++) CHECK(a->fill(a->ctx, s, 1920, RATE) <= 1920);
        off = false;
        sleep_ns(40000000);
    }
}

static void *device_main(void *arg)
{
    AudioOut *a = arg;
    float s[960];
    int quiet = RATE;
    if (atomic_load(&phone)) return phone_main(a), NULL;
    for (u64 next = now_ns(); !atomic_load(&a->stop); next += 9970000) {      // 480 frames
        u64 now = now_ns();
        if (next > now) sleep_ns(next - now);
        else if (now - next > 100000000) next = now;
        if (atomic_load(&a->paused)) continue;
        u64 heard = now_ns() + LATENCY_US * 1000;
        int got = a->fill(a->ctx, s, 480, RATE);
        CHECK(got >= 0 && got <= 480);
        for (int i = 0; i < got; i++) {
            if (fabsf(s[2 * i]) > 0.2f) {
                pthread_mutex_lock(&beep_lock);
                if (quiet > RATE / 4 && n_beeps < MAX_BEEPS) beeps[n_beeps++] = heard + (u64)i * 20833;
                pthread_mutex_unlock(&beep_lock);
                quiet = 0;
            } else {
                quiet++;
            }
        }
    }
    return NULL;
}
AudioOut *audio_open(AudioFill fill, void *ctx)
{
    AudioOut *a = NEW(AudioOut);
    a->fill = fill, a->ctx = ctx;
    atomic_store(&a->paused, true);
    CHECK(thread_start(&a->t, "device", device_main, a));
    return a;
}
void audio_pause(AudioOut *a, bool paused) { atomic_store(&a->paused, paused); }
void audio_flush(AudioOut *a) { (void)a; }
int audio_rate(const AudioOut *a) { (void)a; return RATE; }
i64 audio_latency_us(const AudioOut *a) { (void)a; return LATENCY_US; }
u64 audio_underruns(const AudioOut *a) { return a->underruns; }
void audio_close(AudioOut *a) { atomic_store(&a->stop, true); thread_join(&a->t); free(a); }

// ---- a GL that remembers the luma plane of every texture ----
static struct { int w, h, left, right; bool alive; } tex[256];
static unsigned bound, n_tex;
static void gen_textures(int n, unsigned *id) { while (n--) { CHECK(++n_tex < COUNT(tex)); tex[n_tex].alive = true; *id++ = n_tex; } }
static void delete_textures(int n, const unsigned *id) { for (; n--; id++) { CHECK(tex[*id].alive); tex[*id].alive = false; } }
static void bind_texture(unsigned t, unsigned id) { (void)t; CHECK(!id || tex[id].alive); bound = id; }
static void tex_parameter(unsigned t, unsigned n, int v) { (void)t, (void)n, (void)v; }
static int row_length;
static void pixel_store(unsigned n, int v) { if (n == 0x0CF2) row_length = v; }
static void get_integer(unsigned n, int *v) { *v = n == 0x8069 ? (int)bound : n == 0x0CF5 ? 4 : 0; }
static const unsigned char *get_string(unsigned n) { (void)n; return (const unsigned char *)"2.1"; }
static void tex_image(unsigned t, int l, int i, int w, int h, int b, unsigned f, unsigned y, const void *p)
{
    (void)t, (void)l, (void)i, (void)b, (void)f, (void)y, (void)p;
    tex[bound].w = w, tex[bound].h = h;
}
static void tex_sub(unsigned t, int l, int x, int y, int w, int h, unsigned f, unsigned ty, const void *data)
{
    (void)t, (void)l, (void)f, (void)ty;
    const u8 *p = data;
    CHECK(!x && !y && w == tex[bound].w && h == tex[bound].h && row_length >= w);
    p += (h / 2) * row_length;
    tex[bound].left = p[w / 4], tex[bound].right = p[w * 3 / 4];
}
static void *gl_proc(PipeHost *h, const char *name)
{
    static const struct { const char *name; void *fn; } F[] = {{"glGenTextures", gen_textures}, {"glDeleteTextures", delete_textures},
        {"glBindTexture", bind_texture}, {"glTexParameteri", tex_parameter}, {"glPixelStorei", pixel_store},
        {"glGetIntegerv", get_integer}, {"glGetString", get_string}, {"glTexImage2D", tex_image}, {"glTexSubImage2D", tex_sub}};
    (void)h;
    for (int i = 0; i < COUNT(F); i++) if (!strcmp(F[i].name, name)) return F[i].fn;
    return NULL;
}

static PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .platform = "test", .wake = host_wake, .gl_proc = gl_proc};
static Site site;
static Http *http;

static PipePlayer open_player(const char *query, i64 at, bool paused)
{
    Links l;
    links_make(&l, &site, query);
    PlayerOpen o = {.host = &host, .http = http, .streams = l.s, .n_streams = 2, .start_us = at, .screen_height = 1080,
                    .volume = 1, .rate = 1, .paused = paused};
    PipePlayer p;
    CHECK(player_open(&o, &p));
    return p;
}
static PipePlayerState state(PipePlayer *p)
{
    PipePlayerState s = {.size = sizeof s};
    p->ops->state(p->self, &s);
    CHECK(s.status != PIPE_PLAYER_ERROR);
    return s;
}
static u64 serial;
static int picture(PipePlayer *p)        // number of the picture on the screen now, -1 none
{
    PipeTexture t = {.size = sizeof t};
    if (!p->ops->texture(p->self, now_ns(), &t)) return -1;
    CHECK(t.kind == PIPE_TEX_I420 && t.width == 160 && t.height == 90 && tex[t.id[0]].alive);
    serial = t.serial;
    int n = picture_number(tex[t.id[0]].left, tex[t.id[0]].right);
    CHECK(n >= 0);
    return n;
}
static void close_player(PipePlayer *p, u64 limit_ms)
{
    u64 t = now_ns();
    p->ops->close(p->self);
    CHECK(now_ns() - t < 50000000);
    while (player_live_count()) usleep(1000);
    u64 took = (now_ns() - t) / 1000000;
    if (took > limit_ms) printf("closing took %d ms\n", (int)took);
    CHECK(took <= limit_ms);
}

static void test_seek(void)
{
    PipePlayer p = open_player("", 3000000, true);
    static const int FRAME[] = {75, 0, 1, 49, 50, 51, 123, 299, 200, 7, 298};
    for (int i = 0; i < COUNT(FRAME); i++) {
        if (i) p.ops->seek(p.self, (i64)FRAME[i] * 1000000 / FPS + (i % 2 ? 20000 : 0));     // start or middle of it
        u64 before = i ? serial : 0, limit = now_ns() + 5000000000;
        int n;
        while ((n = picture(&p)) < 0 || serial == before || state(&p).status != PIPE_PLAYER_PAUSED) {
            CHECK(now_ns() < limit);
            usleep(2000);
        }
        if (n != FRAME[i]) printf("seek to picture %d showed %d\n", FRAME[i], n);
        CHECK(n == FRAME[i]);
        CHECK(llabs(state(&p).position_us - ((i64)FRAME[i] * 1000000 / FPS)) <= 20000);
    }
    // Scrubbing: the newest target wins.
    for (int i = 0; i < 60; i++) {
        p.ops->seek(p.self, (i64)(i + 40) * 1000000 / FPS);
        picture(&p);
        usleep(8000);
    }
    for (u64 limit = now_ns() + 5000000000; picture(&p) != 99; usleep(2000)) CHECK(now_ns() < limit);
    // The GL context goes away and comes back: new objects, same picture.
    unsigned names = n_tex;
    for (unsigned i = 1; i <= n_tex; i++) tex[i].alive = false;
    bound = 0;
    p.ops->gl_lost(p.self);
    CHECK(picture(&p) == 99 && n_tex > names);
    close_player(&p, 400);
}

// Sound against picture, measured from outside: when is the beep of second k heard, when is picture k * 25 seen.
static void test_drift(int seconds)
{
    static u64 seen[400];
    n_beeps = 0;
    PipePlayer p = open_player("?old", 0, false);
    u64 opened = now_ns(), limit = opened + (u64)(seconds + 10) * 1000000000, first = 0;
    bool died = false, renewed = false;
    int last = -1;
    u64 died_at = 0;
    while (state(&p).status != PIPE_PLAYER_ENDED) {
        CHECK(now_ns() < limit);
        int n = picture(&p);
        if (n >= 0 && !first) first = now_ns();
        if (n > last) seen[n] = now_ns() + 16666667, last = n;
        if (n > 60 && !died) atomic_store(&site.old_until, 0), died = true, died_at = now_ns();
        if (died && !renewed && now_ns() - died_at > 2000000000) {      // new links two seconds later
            Links l;
            links_make(&l, &site, "");
            p.ops->refresh(p.self, l.s, 2);
            renewed = true;
        }
        usleep(16667);
    }
    PipePlayerState s = state(&p);
    double worst = 0, sum = 0;
    int used = 0;
    for (int i = 0; i < n_beeps; i++) {
        // Beep i belongs to second i; the very first one starts with the picture.
        if (!seen[i * FPS]) continue;
        double off = ((double)beeps[i] - (double)seen[i * FPS]) / 1e6;
        if (fabs(off) > 30) printf("beep %d: %.1f ms\n", i, off);
        worst = fmax(worst, fabs(off)), sum += off, used++;
    }
    printf("first picture after %d ms; %d beeps, sound minus picture: mean %.1f ms, worst %.1f ms; shown %d dropped %d underruns %d\n",
           (int)((first - opened) / 1000000), n_beeps, sum / MAX(used, 1), worst, (int)s.frames_shown, (int)s.frames_dropped,
           (int)s.audio_underruns);
    CHECK(renewed && n_beeps == seconds && used >= seconds - 1 && worst < 40);
    CHECK(s.audio_underruns == 0 && last == seconds * FPS - 1);
    atomic_store(&site.old_until, -1);
    close_player(&p, 400);
}

// The picture goes and comes back while the sound plays on without a gap.
static void test_sound_only(void)
{
    PipePlayer p = open_player("", 1000000, false);
    for (u64 limit = now_ns() + 5000000000; picture(&p) < 30; usleep(2000)) CHECK(now_ns() < limit);
    u64 underruns = state(&p).audio_underruns;
    i64 last = state(&p).position_us;
    u64 looked = now_ns();
    p.ops->max_height(p.self, -1);
    for (u64 limit = now_ns() + 1500000000; now_ns() < limit; usleep(2000)) {
        PipePlayerState s = state(&p);
        i64 passed = (i64)(now_ns() - looked) / 1000;      // a busy machine may look late, too
        looked = now_ns();
        if (s.status != PIPE_PLAYER_PLAYING || s.position_us < last || s.position_us - last > passed + 100000)
            fprintf(stderr, "status %d, from %lld to %lld in %lld us, %d underruns\n", (int)s.status, (long long)last,
                    (long long)s.position_us, (long long)passed, (int)s.audio_underruns);
        CHECK(s.status == PIPE_PLAYER_PLAYING && s.position_us >= last && s.position_us - last <= passed + 100000);
        last = s.position_us;
    }
    CHECK(state(&p).height == 0);
    p.ops->max_height(p.self, 0);
    int n = 0;
    for (u64 limit = now_ns() + 5000000000; !state(&p).height || (n = picture(&p)) < last / 40000; usleep(2000)) CHECK(now_ns() < limit);
    CHECK(llabs((i64)n * 40000 - state(&p).position_us) < 200000 && state(&p).audio_underruns == underruns);
    p.ops->max_height(p.self, -1);
    p.ops->seek(p.self, 9000000);   // both at once
    for (u64 limit = now_ns() + 5000000000; state(&p).position_us < 9100000; usleep(2000)) CHECK(now_ns() < limit);
    close_player(&p, 400);
    p = open_player("", 2000000, false);
    p.ops->max_height(p.self, -1);   // before anything was opened
    for (u64 limit = now_ns() + 5000000000; state(&p).position_us < 2500000 || state(&p).height; usleep(2000)) CHECK(now_ns() < limit);
    p.ops->max_height(p.self, 0);
    for (u64 limit = now_ns() + 5000000000; picture(&p) < 62; usleep(2000)) CHECK(now_ns() < limit);
    close_player(&p, 400);
}

// Sound that starts late and swallows a lot at once must neither run dry at the start nor stop the video for good.
static void test_phone(void)
{
    atomic_store(&phone, true);
    for (int i = 0; i < 6; i++) {
        PipePlayer p = open_player("", 1000000 * i, false);
        u64 limit = now_ns() + 4000000000;
        for (; state(&p).position_us < 1000000 * i + 700000; usleep(2000)) {
            picture(&p);
            CHECK(now_ns() < limit);
        }
        CHECK(state(&p).audio_underruns <= 1);   // a busy machine may miss one, a loop has many
        close_player(&p, 400);
    }
    atomic_store(&phone, false);
}

static void test_open_close(int times)
{
    for (int i = 0; i < times; i++) {
        PipePlayer p = open_player("", (i % 5) * 1000000, false);
        for (int k = 0; k < i % 7; k++) {
            picture(&p);
            if (k == 3) p.ops->seek(p.self, 5000000);
            if (k == 4) p.ops->rate(p.self, 1.5f);
            usleep((useconds_t)(i * 700 % 20000));
        }
        close_player(&p, 1000);
        for (unsigned t = 1; t <= n_tex; t++) CHECK(!tex[t].alive);
        n_tex = bound = 0;
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    char err[160] = "";
    if (!player_self_test(err, sizeof err)) printf("%s\n", err);
    CHECK(!err[0]);
    make_clips(&site, 12);
    site_start(&site);
    http = http_new(NULL);
    test_seek();
    test_sound_only();
    test_phone();
    fprintf(stderr, "phone: ok\n");
    puts("seek: ok");
    n_tex = bound = 0;
    test_drift(12);
    puts("drift and link exchange: ok");
    n_tex = bound = 0;
    test_open_close(50);
    puts("open and close: ok");
    http_free(http);
    site_stop(&site);
}
