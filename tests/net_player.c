// Plays a real video from the network the way the app does: first with quick links, which may stop working after
// about a minute of video, then with durable ones. Usage: net_player quick.tsv full.tsv [start seconds] [seconds] [max height, -1: only the sound]
// Lines of the files: id, height, fps, bitrate, bytes, vcodec, acodec, url (tab separated). The second file may
// appear later; it is taken over when it does. Sound goes to the real device at volume 0.
#include "../core/media/player.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void *gl_proc(PipeHost *h, const char *name) { (void)h; return (void *)eglGetProcAddress(name); }
static void wake(PipeHost *h) { (void)h; }

static int load(const char *path, Arena *a, PipeStream *s, int cap)
{
    Buf b = {0};
    int n = 0;
    if (!file_read(path, 1 << 24, &b)) return 0;
    Str text = {b.p, b.n};
    while (text.n && n < cap) {
        Str line = str_cut(&text, '\n'), f[8];
        for (int i = 0; i < 8; i++) f[i] = str_cut(&line, '\t');
        i64 v[4] = {0};
        for (int i = 0; i < 4; i++) str_i64(f[i + 1], &v[i]);
        if (!f[7].n) continue;
        s[n++] = (PipeStream){sizeof *s, str_c(a, f[0]), str_c(a, f[7]), "", str_c(a, f[5]), str_c(a, f[6]),
                              (int)v[0], (int)v[1], (int)v[2], v[3], 0};
    }
    buf_free(&b);
    return n;
}

int main(int argc, char **argv)
{
    static PipeStream s[256];
    if (argc < 3) return 2;
    int start = argc > 3 ? atoi(argv[3]) : 0, seconds = argc > 4 ? atoi(argv[4]) : 20;
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (!eglInitialize(dpy, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API) ||
        !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL)))
        return puts("no EGL"), 1;
    Arena a = {0};
    PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .platform = "test", .wake = wake, .gl_proc = gl_proc};
    Http *http = http_new(NULL);
    int n = load(argv[1], &a, s, COUNT(s));
    PlayerOpen o = {.host = &host, .http = http, .streams = s, .n_streams = n, .start_us = start * 1000000ll,
                    .screen_height = 1080, .rate = 1, .max_height = argc > 5 ? atoi(argv[5]) : 0};
    PipePlayer p;
    u64 t0 = now_ns(), first = 0, worst_gap = 0, last = 0, refresh_seen = 0, exchanged = 0, slowest = 0, next = t0;
    if (!n || !player_open(&o, &p)) return puts("cannot open"), 1;
    PipePlayerState st = {.size = sizeof st};
    int status = -1;
    for (u64 serial = 0; now_ns() - t0 < (u64)(seconds + 15) * 1000000000;) {
        PipeTexture t = {.size = sizeof t};
        u64 before = now_ns();
        int got = p.ops->texture(p.self, before, &t);
        u64 now = now_ns();
        slowest = MAX(slowest, now - before);
        if (got && t.serial != serial) {
            if (!first) printf("%6d ms: first picture, %dx%d\n", (int)(((first = now) - t0) / 1000000), t.width, t.height);
            else worst_gap = MAX(worst_gap, now - last);
            last = now, serial = t.serial;
        }
        p.ops->state(p.self, &st);
        if ((int)st.status != status)
            printf("%6d ms: status %d, position %d ms, %s/%s %dp%d %s\n", (int)((now - t0) / 1000000), status = (int)st.status,
                   (int)(st.position_us / 1000), st.video_codec, st.audio_codec, st.height, st.fps, st.error);
        if (st.needs_refresh && !refresh_seen)
            printf("%6d ms: links refused, %d ms buffered\n", (int)(((refresh_seen = now) - t0) / 1000000),
                   (int)((st.buffered_us - st.position_us) / 1000));
        if (!exchanged && (n = load(argv[2], &a, s, COUNT(s)))) {
            p.ops->refresh(p.self, s, n);
            printf("%6d ms: links exchanged\n", (int)(((exchanged = now_ns()) - t0) / 1000000));
        }
        if (st.status == PIPE_PLAYER_ERROR || st.position_us >= (start + seconds) * 1000000ll) break;
        next += 16666667;                 // a 60 Hz display
        now = now_ns();
        if (next > now) sleep_ns(next - now);
        else next = now;
    }
    printf("played to %d ms at %dp%d %s, buffered to %d ms; shown %d, dropped %d, underruns %d; longest picture %d ms, "
           "slowest texture() %.1f ms, refused %d, still refused %d\n", (int)(st.position_us / 1000), st.height, st.fps,
           st.video_codec, (int)(st.buffered_us / 1000), (int)st.frames_shown, (int)st.frames_dropped, (int)st.audio_underruns,
           (int)(worst_gap / 1000000), (double)slowest / 1e6, refresh_seen != 0, (int)st.needs_refresh);
    p.ops->close(p.self);
    t0 = now_ns();
    while (player_live_count()) usleep(1000);
    printf("closed in %d ms\n", (int)((now_ns() - t0) / 1000000));
    http_free(http);
    arena_free(&a);
    return st.status == PIPE_PLAYER_ERROR;
}
