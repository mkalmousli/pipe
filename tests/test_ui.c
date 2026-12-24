// The whole core with invented videos on an offscreen surface: input, a swap in the middle of everything, and
// what a frame costs. Fakes replace the network, the extractor and the player.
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

enum { W = 1280, H = 720 };
const PipeCore *pipe_core_entry(uint32_t abi);
typedef struct Peek { PipeHost *host; Ui *ui; } Peek;   // how struct Core begins
static Ui *ui_of(void *core) { return ((Peek *)core)->ui; }

static int fullscreen, quits;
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
static void h_awake(PipeHost *h, int on) { (void)h; (void)on; }
static void h_quit(PipeHost *h) { (void)h; quits++; }

static const PipeCore *core;
static PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .platform = "test", .runtime_dir = "", .exec_dir = "", .gles = 1,
    .wake = h_wake, .log = h_log, .offer_core = h_offer, .swap_state = h_swap, .gl_proc = h_proc, .set_title = h_title,
    .set_fullscreen = h_full, .is_fullscreen = h_is_full, .text_input = h_text, .set_clipboard = h_copy, .get_clipboard = h_paste,
    .open_url = h_url, .keep_awake = h_awake, .quit = h_quit};
static u32 form;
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
    PipeFrame f = {.size = sizeof f, .width = W, .height = H, .scale = 1, .form = form, .now_ns = now, .events = e, .n_events = n};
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
    for (u64 end = now_ns() + (u64)ms * 1000000; now_ns() < end; sleep_ns(4000000)) step(c, NULL, 0);
}

static void key(void *c, int k)
{
    PipeEvent e[2] = {{.type = PIPE_EV_KEY_DOWN, .key = k}, {.type = PIPE_EV_KEY_UP, .key = k}};
    step(c, e, 2);
}

static void type(void *c, const char *text)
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

// Gives everything to a second core as the host does it and expects the very same picture and state. In `soft`
// the picture may differ: thumbnails there were first loaded for a larger place and are now decoded to fit.
static void *swap_but(void *old, const char *where, Rect soft)
{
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
    assert(s1 && s2 && !strcmp(s1, s2));
    arena_free(&m);
    free(a);
    free(b);
    retiring[n_retiring++] = old;
    buf_free(&copy);
    return next;
}

static void *swap(void *old, const char *where) { return swap_but(old, where, (Rect){0}); }

static Page *top(void *c) { return page_top(ui_of(c)); }

static void desktop(void)
{
    form = PIPE_FORM_DESKTOP;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 200);
    c = swap(c, "first start");
    key(c, '/');
    type(c, "/");
    type(c, "tidal pwer");
    for (int i = 0; i < 3; i++) key(c, PIPE_KEY_LEFT);
    type(c, "o");
    assert(!strcmp(ui_of(c)->field.text, "tidal power") && ui_of(c)->field.cursor == 8);
    settle(c, 400);
    c = swap(c, "typing");
    assert(ui_of(c)->field.active && ui_of(c)->field.cursor == 8);
    key(c, PIPE_KEY_ENTER);
    settle(c, 900);
    assert(top(c)->kind == PG_SEARCH && top(c)->items.n == 24);
    PipeEvent wheel = {.type = PIPE_EV_WHEEL, .x = 600, .y = 400, .dy = 900};
    step(c, &wheel, 1);
    settle(c, 1200);
    assert(top(c)->scroll.pos == 900 && top(c)->items.n > 24);
    c = swap(c, "results");
    assert(top(c)->scroll.pos == 900);
    PipeEvent click[2] = {{.type = PIPE_EV_POINTER_DOWN, .x = 300, .y = 300}, {.type = PIPE_EV_POINTER_UP, .x = 300, .y = 300}};
    step(c, click, 2);
    settle(c, 1600);
    assert(top(c)->kind == PG_WATCH && watch_playing(ui_of(c)) && ui_of(c)->w.n_comments == 10);
    key(c, 'k');
    key(c, 'c');
    settle(c, 1500);
    assert(ui_of(c)->w.paused && ui_of(c)->w.captions.n == 2000);
    c = swap_but(c, "paused video with captions", (Rect){917, 80, 140, 640});
    assert(ui_of(c)->w.player.ops && ui_of(c)->w.paused);
    key(c, 'l');
    assert(watch_position(ui_of(c)) > 9000000);
    key(c, 'f');
    settle(c, 900);
    assert(fullscreen);
    c = swap(c, "whole screen");
    key(c, PIPE_KEY_ESCAPE);
    assert(!fullscreen && top(c)->kind == PG_WATCH);
    key(c, PIPE_KEY_ESCAPE);
    settle(c, 700);
    assert(top(c)->kind == PG_SEARCH && top(c)->scroll.pos == 900 && ui_of(c)->w.video);
    c = swap(c, "small player");
    PipeEvent link = {.type = PIPE_EV_OPEN_URL, .text = "https://video.invalid/watch/9"};
    step(c, &link, 1);
    settle(c, 2200);
    assert(top(c)->kind == PG_WATCH && str_eq(ui_of(c)->w.video->v.id, S("fake09")));
    // The program ends while a video plays: the place is remembered.
    core->destroy(c);
    stop_old();
    c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 700);
    assert(ui_of(c)->store.history.n == 2 && ui_of(c)->store.n_searches == 1);
    core->destroy(c);
    assert(player_live_count() == 0);
}

static int reach(void *c, int k, int times)
{
    int moved = 0;
    for (int i = 0; i < times; i++) {
        u64 before = ui_of(c)->focus;
        key(c, k);
        moved += ui_of(c)->focus != before;
        settle(c, 60);
    }
    return moved;
}

static void tv(void)
{
    form = PIPE_FORM_TV;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 900);
    assert(ui_of(c)->focus);
    assert(reach(c, PIPE_KEY_DOWN, 1) == 1 || top(c)->scroll.max == 0);
    assert(reach(c, PIPE_KEY_DOWN, 4) >= 3);
    settle(c, 500);
    assert(top(c)->scroll.pos > 100);   // the page follows the focus
    const Hit *f = NULL;
    for (int i = 0; i < ui_of(c)->n_hits; i++)
        if (ui_of(c)->hits[i].id == ui_of(c)->focus) f = &ui_of(c)->hits[i];
    assert(f && f->r.y >= 0 && f->r.y + f->r.h <= H);
    c = swap_but(c, "remote on home", (Rect){178, 0, 274, 76});   // the row above has a video that is in the grid too
    key(c, PIPE_KEY_ENTER);
    settle(c, 6500);   // the controls go away
    assert(top(c)->kind == PG_WATCH && !controls_up(ui_of(c)));
    i64 at = watch_position(ui_of(c));
    key(c, PIPE_KEY_RIGHT);
    assert(watch_position(ui_of(c)) >= at + 9000000 && controls_up(ui_of(c)));
    reach(c, PIPE_KEY_DOWN, 3);
    settle(c, 600);
    assert(top(c)->scroll.pos > H * 0.5f);
    key(c, PIPE_KEY_BACK);
    settle(c, 600);
    assert(top(c)->kind == PG_WATCH && top(c)->scroll.pos == 0);
    for (int i = 0; i < 3 && top(c)->kind == PG_WATCH; i++) key(c, PIPE_KEY_BACK);
    assert(top(c)->kind == PG_HOME);
    reach(c, PIPE_KEY_LEFT, 6);
    Ui *ui = ui_of(c);
    assert(ui->focus == id_at(ID("tab"), 0));
    static const PageKind pages[] = {PG_SEARCH, PG_LIBRARY, PG_SETTINGS};
    for (int i = 0; i < 3; i++) {
        reach(c, PIPE_KEY_DOWN, 1);
        key(c, PIPE_KEY_ENTER);
        settle(c, 300);
        assert(top(c)->kind == pages[i]);
        reach(c, PIPE_KEY_LEFT, 8);
        assert(ui->focus == id_at(ID("tab"), (u64)i + 1));
    }
    for (int i = 0; i < 6 && !quits; i++) key(c, PIPE_KEY_BACK);
    assert(quits == 1);
    core->destroy(c);
    stop_old();
}

static double cpu_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static void rest_and_cost(void)
{
    form = PIPE_FORM_DESKTOP;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 3500);
    now = MAX(now + 16666667, now_ns());
    u64 wait = frame_at(c, NULL, 0);
    assert(wait > UINT64_C(1000000000));   // nothing moves: no frames
    double t = cpu_ms();
    for (int i = 0; i < 200; i++) step(c, NULL, 0);
    printf("home: %.2f ms of CPU per frame including the software GL's share on this thread\n", (cpu_ms() - t) / 200);
    core->destroy(c);
}

int main(void)
{
    char data[] = "ui-data-XXXXXX", cache[] = "ui-cache-XXXXXX";
    assert(mkdtemp(data) && mkdtemp(cache));
    Arena a = {0};
    char here[1024];
    assert(getcwd(here, sizeof here));
    host.data_dir = arena_fmt(&a, "%s/%s", here, data);
    host.cache_dir = arena_fmt(&a, "%s/%s", here, cache);
    open_gl();
    core = pipe_core_entry(PIPE_ABI);
    char err[200] = "";
    assert(core && !pipe_core_entry(PIPE_ABI + 1) && core->self_test(err, sizeof err) == 0);
    desktop();
    tv();
    rest_and_cost();
    // A state that is damaged or from another planet must not hurt.
    static const char *const odd[] = {"", "{", "[]", ("{\"pages\":[{\"kind\":\"future\"},{\"kind\":\"list\"}],\"menu\":{\"kind\":3},"
        "\"watch\":{\"video\":7},\"field\":{\"text\":\"\xc3\xa4\",\"cursor\":1},\"motion\":[[],[1,2]],\"pointer\":[null,2]}")};
    for (int i = 0; i < COUNT(odd); i++) {
        PipeHandoff h = {.size = sizeof h, .state = odd[i], .state_len = strlen(odd[i])};
        void *c = start(&h);
        core->adopt(c, &h);
        settle(c, 100);
        core->destroy(c);
    }
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&a);
    puts("ok");
    return 0;
}
