// Runs the whole core in a hidden GL surface with the fakes, its own clock and a host that only counts.
// Included once by test_ui.c and test_tv.c.
#ifndef UI_HARNESS_H
#define UI_HARNESS_H
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "fakes/fake_extract.c"
#include "fakes/fake_http.c"
#include "fakes/fake_player.c"
#include "fakes/fake_update.c"
#include "../core/ui/ui.h"

#ifndef UI_SIZE
#define UI_SIZE W = 1280, H = 720
#endif
enum { UI_SIZE };
const PipeCore *pipe_core_entry(uint32_t abi);
typedef struct Peek { PipeHost *host; Ui *ui; } Peek;   // how struct Core begins
static Ui *ui_of(void *core) { return ((Peek *)core)->ui; }

static int fullscreen, quits, awake;
static char clipboard[512];
static void h_wake(PipeHost *h) { (void)h; }
static void h_log(PipeHost *h, int level, const char *line) { (void)h; if (level > 1) fprintf(stderr, "%s\n", line); }
static int h_offer(PipeHost *h, const char *d) { (void)h; (void)d; return 1; }
static int h_swap(PipeHost *h) { (void)h; return 0; }
static void *h_proc(PipeHost *h, const char *n) { (void)h; return (void *)eglGetProcAddress(n); }
static void h_title(PipeHost *h, const char *t) { (void)h; assert(t); }
static void h_full(PipeHost *h, int on) { (void)h; fullscreen = on; }
static int h_is_full(PipeHost *h) { (void)h; return fullscreen; }
static void h_text(PipeHost *h, int on, float x, float y, float w, float z) { (void)h; (void)on; (void)x; (void)y; (void)w; (void)z; }
static void h_copy(PipeHost *h, const char *t) { (void)h; scopy(clipboard, sizeof clipboard, t); }
static const char *h_paste(PipeHost *h) { (void)h; return clipboard; }
static void h_url(PipeHost *h, const char *u) { (void)h; (void)u; }
static void h_awake(PipeHost *h, int on) { (void)h; awake = on; }
static int ticks;
__attribute__((unused)) static void h_haptic(PipeHost *h, int kind) { (void)h; (void)kind; ticks++; }
static void h_quit(PipeHost *h) { (void)h; quits++; }

static struct { int calls, open; u32 flags; char title[200]; i64 position_us; } told;   // what the system's controls show

static void h_now(PipeHost *h, const PipeNow *n)
{
    (void)h;
    told.calls++;
    told.open = n != NULL;
    if (!n) return;
    assert(n->size == sizeof *n && n->title && n->artist && n->picture);
    told.flags = n->flags;
    told.position_us = n->position_us;
    scopy(told.title, sizeof told.title, n->title);
}

static const PipeCore *core;
static PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .platform = "test", .runtime_dir = "", .exec_dir = "", .gles = 1,
    .wake = h_wake, .log = h_log, .offer_core = h_offer, .swap_state = h_swap, .gl_proc = h_proc, .set_title = h_title,
    .set_fullscreen = h_full, .is_fullscreen = h_is_full, .text_input = h_text, .set_clipboard = h_copy, .get_clipboard = h_paste,
    .open_url = h_url, .keep_awake = h_awake, .quit = h_quit, .haptic = h_haptic, .now_playing = h_now};
static u32 form;
static float ui_scale = 1;
static u64 now;   // the tests' own clock, always ahead in steps of a frame

static void open_gl(void)
{
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay d = get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    assert(eglInitialize(d, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    EGLint want[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                     EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE}, size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE},
           version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE}, n = 0;
    EGLConfig c;
    assert(eglChooseConfig(d, want, &c, 1, &n) && n == 1);
    EGLSurface s = eglCreatePbufferSurface(d, c, size);
    EGLContext x = eglCreateContext(d, c, EGL_NO_CONTEXT, version);
    assert(s && x && eglMakeCurrent(d, s, s, x));
}

static u64 frame_at(void *c, const PipeEvent *e, int n)
{
    PipeFrame f = {.size = sizeof f, .width = W, .height = H,   .scale = ui_scale, .form = form, .now_ns = now, .events = e, .n_events = n};
    return core->frame(c, &f);
}

static void step(void *c, const PipeEvent *e, int n)
{
    u64 real = now_ns();
    now = MAX(now + 16666667, real);
    frame_at(c, e, n);
}

static void settle(void *c, int ms)
{
    // At least the frames that a screen would show in this time: motion advances by frames, and a busy machine draws few.
    u64 end = now_ns() + (u64)ms * 1000000;
    for (int frames = 0; frames < ms / 16 || now_ns() < end; frames++, sleep_ns(4000000)) step(c, NULL, 0);
}

__attribute__((unused)) static void key(void *c, int k)
{
    PipeEvent e[2] = {{.type = PIPE_EV_KEY_DOWN, .key = k}, {.type = PIPE_EV_KEY_UP, .key = k}};
    step(c, e, 2);
}

__attribute__((unused)) static void type(void *c, const char *text)
{
    PipeEvent e = {.type = PIPE_EV_TEXT, .text = text};
    step(c, &e, 1);
}

static u8 *grab(void)
{
    u8 *p = xalloc(W * H * 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return p;
}

static void *start(const PipeHandoff *from)
{
    void *c = core->create(&host);
    assert(c);
    int r;
    while (!(r = core->prepare(c, from, 4000000))) sleep_ns(1000000);
    assert(r == 1);
    return c;
}

// As in the program, an old core stays until the player it opened is closed.
static void *retiring[8];
static int n_retiring;

static void stop_old(void)
{
    while (n_retiring) {
        void *c = retiring[--n_retiring];
        for (int i = 0; !core->retired(c); i++) {
            assert(i < 5000);
            sleep_ns(1000000);
        }
        core->destroy(c);
    }
}

static void dump(const char *path, const u8 *p)
{
    FILE *f = fopen(path, "wb");
    assert(f);
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int y = H - 1; y >= 0; y--)
        for (int x = 0; x < W; x++) fwrite(p + (y * W + x) * 4, 1, 3, f);
    fclose(f);
}

// The first search for fonts takes seconds on a new system, and until then there are boxes in place of some letters.
static void wait_for_fonts(void *c)
{
    PipeHandoff all = {.size = sizeof all};
    core->snapshot(c, &all);
    Buf state = {0};
    buf_add(&state, all.state, all.state_len);
    size_t at = 0;
    for (int i = 0; !gfx_fonts_ready(ui_of(c)->g, (Str){state.p, state.n}, &at); i++) {
        assert(i < 30000);
        sleep_ns(1000000);
    }
    buf_free(&state);
}

// Gives everything to a second core as the host does it and expects the very same picture and state. In `soft`
// the picture may differ: thumbnails there were first loaded for a larger place and are now decoded to fit.
static void *swap_but(void *old, const char *where, Rect soft)
{
    wait_for_fonts(old);
    PipeHandoff preview = {.size = sizeof preview}, h = {.size = sizeof h}, again = {.size = sizeof again};
    core->snapshot(old, &preview);
    Buf copy = {0};
    buf_add(&copy, preview.state, preview.state_len);
    preview.state = copy.p;
    void *next = start(&preview);
    now = MAX(now, now_ns()) + 16666667;
    frame_at(old, NULL, 0);
    frame_at(old, NULL, 0);
    u8 *a = grab();
    core->handoff(old, &h);
    core->adopt(next, &h);
    core->snapshot(next, &again);
    // "scale" is only known once a frame was drawn, and the pictures are those of the last frame.
    const char *s0 = strstr(h.state, "\"pages\""), *sn = strstr(again.state, "\"pages\"");
    ui_of(next)->now = now;
    frame_at(next, NULL, 0);
    u8 *b = grab();
    int wrong = 0;
    for (int i = 0; i < W * H * 4; i++) {
        float x = (float)(i / 4 % W), y = (float)(H - 1 - i / 4 / W);
        wrong += abs(a[i] - b[i]) > 1 && !inside(soft, x, y);
    }
    if (wrong) {
        fprintf(stderr, "%s: %d bytes differ after the swap, see before.ppm and after.ppm\n", where, wrong);
        dump("before.ppm", a);
        dump("after.ppm", b);
    }
    assert(!wrong);
    Arena m = {0};
    const J *o = json_parse(&m, str(s0 ? h.state : "")), *q = json_parse(&m, str(sn ? again.state : ""));
    static const char *const same[] = {"focus", "hot", "toast"};
    for (int i = 0; i < COUNT(same); i++) assert(str_eq(json_str(o, same[i]), json_str(q, same[i])));
    core->snapshot(next, &again);
    q = json_parse(&m, (Str){again.state, again.state_len});
    assert(o && q && json_get(o, "pages")->count == json_get(q, "pages")->count);
    const char *s1 = strstr(h.state, "\"store\""), *s2 = strstr(again.state, "\"store\"");
    if (s1 && s2 && strcmp(s1, s2)) {
        int at = 0;
        while (s1[at] == s2[at]) at++;
        fprintf(stderr, "%s: the state changed\n%.160s\n%.160s\n", where, s1 + MAX(at - 60, 0), s2 + MAX(at - 60, 0));
    }
    assert(s1 && s2 && !strcmp(s1, s2));
    arena_free(&m);
    free(a);
    free(b);
    retiring[n_retiring++] = old;
    buf_free(&copy);
    return next;
}

__attribute__((unused)) static void *swap(void *old, const char *where) { return swap_but(old, where, (Rect){0}); }

// Live videos cannot be sought in, so tests that open any card do without them.
__attribute__((unused)) static void drop_live(Ui *ui)
{
    for (int i = ui->store.feed.n - 1; i >= 0; i--)
        if (ui->store.feed.v[i]->v.live)
            items_remove(&ui->store.feed, i);
}

__attribute__((unused)) static Page *top(void *c) { return page_top(ui_of(c)); }
#endif
