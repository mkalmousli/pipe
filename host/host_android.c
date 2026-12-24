// The render thread of the Android host: GL context, frames in step with the display, life of the core.
// It is the "main thread" of abi/pipe_abi.h and lives as long as the process shows or plays something,
// not as long as an activity: Android may throw the activity away and make a new one while audio plays on.
#include "host_android.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/asset_manager.h>
#include <android/choreographer.h>
#include <android/configuration.h>
#include <android/log.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

#ifndef PIPE_HOST_BUILD
#define PIPE_HOST_BUILD 1u
#endif
#if defined __aarch64__
#define PLATFORM "android-aarch64"
#elif defined __x86_64__
#define PLATFORM "android-x86_64"
#else
#error "only 64-bit Android: the frame clock would overflow otherwise"
#endif
#define MS UINT64_C(1000000)

Droid droid = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

typedef struct Render {
    EGLDisplay display;
    EGLConfig config;
    EGLContext context;
    EGLSurface nothing, surface;   // nothing: one pixel, keeps the context usable without a window
    ANativeWindow *window;         // one reference
    u32 window_seen;
    HostCore *core;
    AChoreographer *clock;
    bool asked, vsync;             // a frame callback is on its way; it has arrived
    u64 vsync_ns, last_ns;         // now_ns of frames never goes back
    u64 due;                       // when the core wants a frame, UINT64_MAX: when something happens
    bool drawn, hidden, fullscreen, typing, awake;
    float field[4];                // where the text field is, for opening the keyboard again
    char *clipboard;
    Screen screen;
} Render;

void droid_log(int level, const char *line)
{
    static const int prio[] = {ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR};
    __android_log_write(prio[CLAMP(level, 0, 3)], "pipe", line);
}

void droid_wake(void)
{
    atomic_store(&droid.woken, true);
    pthread_mutex_lock(&droid.lock);
    if (droid.looper) ALooper_wake(droid.looper);
    pthread_mutex_unlock(&droid.lock);
}

void droid_window(ANativeWindow *w)
{
    pthread_mutex_lock(&droid.lock);
    ANativeWindow *old = droid.window;
    droid.window = w;
    u32 wish = ++droid.window_wish;
    if (droid.looper) ALooper_wake(droid.looper);
    // Android wants the surface back when this returns. A core that hangs must not take the UI thread with
    // it: after two seconds go on. The window is counted, so the worst that follows is a failed swap.
    for (u64 end = now_ns() + 2000 * MS; !w && droid.running && (i32)(droid.window_done - wish) < 0;) {
        u64 now = now_ns();
        if (now >= end) break;
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        u64 until = (u64)t.tv_nsec + (end - now);
        t.tv_sec += (time_t)(until / (1000 * MS)), t.tv_nsec = (long)(until % (1000 * MS));
        pthread_cond_timedwait(&droid.changed, &droid.lock, &t);
    }
    pthread_mutex_unlock(&droid.lock);
    if (old) ANativeWindow_release(old);
}

// ---- GL ----
static bool context_make(Render *r)
{
    for (int version = 3; version >= 2; version--) {
        const EGLint want[] = {EGL_RENDERABLE_TYPE, version == 3 ? EGL_OPENGL_ES3_BIT_KHR : EGL_OPENGL_ES2_BIT,
                               EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                               EGL_BLUE_SIZE, 8, EGL_NONE};
        const EGLint attr[] = {EGL_CONTEXT_CLIENT_VERSION, version, EGL_NONE};
        const EGLint one[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        EGLint n = 0;
        if (!eglChooseConfig(r->display, want, &r->config, 1, &n) || n < 1) continue;
        r->context = eglCreateContext(r->display, r->config, EGL_NO_CONTEXT, attr);
        if (r->context == EGL_NO_CONTEXT) continue;
        r->nothing = eglCreatePbufferSurface(r->display, r->config, one);
        if (r->nothing != EGL_NO_SURFACE && eglMakeCurrent(r->display, r->nothing, r->nothing, r->context)) return true;
        if (r->nothing != EGL_NO_SURFACE) eglDestroySurface(r->display, r->nothing);
        eglDestroyContext(r->display, r->context);
    }
    r->context = EGL_NO_CONTEXT, r->nothing = EGL_NO_SURFACE;
    return false;
}

static void surface_drop(Render *r)
{
    if (r->surface == EGL_NO_SURFACE) return;
    eglMakeCurrent(r->display, r->nothing, r->nothing, r->context);
    eglDestroySurface(r->display, r->surface);
    r->surface = EGL_NO_SURFACE;
}

static bool surface_make(Render *r)
{
    if (r->surface != EGL_NO_SURFACE) return true;
    if (!r->window || r->context == EGL_NO_CONTEXT) return false;
    r->surface = eglCreateWindowSurface(r->display, r->config, r->window, NULL);
    if (r->surface != EGL_NO_SURFACE && eglMakeCurrent(r->display, r->surface, r->surface, r->context)) {
        eglSwapInterval(r->display, 1);
        return true;
    }
    LOGW("no surface: EGL error 0x%x", (unsigned)eglGetError());
    surface_drop(r);
    return false;
}

static void context_drop(Render *r)
{
    eglMakeCurrent(r->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (r->surface != EGL_NO_SURFACE) eglDestroySurface(r->display, r->surface);
    if (r->nothing != EGL_NO_SURFACE) eglDestroySurface(r->display, r->nothing);
    if (r->context != EGL_NO_CONTEXT) eglDestroyContext(r->display, r->context);
    r->surface = r->nothing = EGL_NO_SURFACE, r->context = EGL_NO_CONTEXT;
}

// The driver was reset (a GPU hang, on some devices sleep). The video plays on, its picture is made again.
static void context_again(Render *r)
{
    LOGW("GL context lost");
    eglMakeCurrent(r->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    hostcore_context_lost(r->core);
    context_drop(r);
    if (context_make(r)) hostcore_context_created(r->core);
    else {
        LOGE("no new GL context");
        atomic_store(&droid.quit, true);
    }
}

// ---- what the core may ask for ----
static Render *render_of(PipeHost *h) { return h->self; }
static void on_wake(PipeHost *h) { (void)h, droid_wake(); }
static void on_log(PipeHost *h, int level, const char *line) { (void)h, droid_log(level, line); }
static void on_quit(PipeHost *h) { (void)h, atomic_store(&droid.quit, true), droid_wake(); }
static int is_fullscreen(PipeHost *h) { return render_of(h)->fullscreen; }
static void set_title(PipeHost *h, const char *s) { (void)h, java_text("title", s); }
static void haptic(PipeHost *h, int kind) { (void)h, java_flag("buzz", kind == PIPE_HAPTIC_FIRM); }
static void now_playing(PipeHost *h, const PipeNow *now) { (void)h, java_now(now); }
static void set_clipboard(PipeHost *h, const char *s) { (void)h, java_text("copy", s); }

// "de" out of the system's settings, without a detour through Java.
static const char *system_language(char out[3])
{
    AConfiguration *c = AConfiguration_new();
    AConfiguration_fromAssetManager(c, droid.assets);
    AConfiguration_getLanguage(c, out);
    AConfiguration_delete(c);
    out[2] = 0;
    return out;
}

static void *gl_proc(PipeHost *h, const char *name)
{
    (void)h;
    void *p = dlsym(RTLD_DEFAULT, name);   // libGLESv2 is linked; it also has what ES 3 added
    return p ? p : (void *)(uintptr_t)eglGetProcAddress(name);
}

static void set_fullscreen(PipeHost *h, int on)
{
    Render *r = render_of(h);
    if (r->fullscreen == !!on) return;
    r->fullscreen = !!on;
    java_flag("fullscreen", on);
}

static void text_input(PipeHost *h, int on, float x, float y, float w, float height)
{
    Render *r = render_of(h);
    r->field[0] = x, r->field[1] = y, r->field[2] = x + w, r->field[3] = y + height;
    if (r->typing == !!on) return;   // a core may say this every frame
    r->typing = !!on;
    java_flag("keyboard", on);
}

static const char *get_clipboard(PipeHost *h)
{
    Render *r = render_of(h);
    free(r->clipboard);
    return r->clipboard = java_clipboard();
}

static void open_url(PipeHost *h, const char *url)
{
    (void)h;
    char link[4096];
    // Only web links: intent:, file: and friends would let a video description start other apps.
    if (find_link(str(url), link, sizeof link) && !strcmp(link, url)) java_text("open", link);
}

static void keep_awake(PipeHost *h, int on)
{
    Render *r = render_of(h);
    if (r->awake == !!on) return;
    r->awake = !!on;
    atomic_store(&droid.playing, r->awake);
    java_flag("awake", on);
}

// ---- frames ----
static void on_vsync(long ns, void *ctx)
{
    Render *r = ctx;
    r->asked = false, r->vsync = true, r->vsync_ns = (u64)ns;
}

static void ask_vsync(Render *r)
{
    if (r->asked) return;
    r->asked = true;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"   // its successor needs Android 10; long has 64 bits here
    AChoreographer_postFrameCallback(r->clock, on_vsync, r);
#pragma clang diagnostic pop
}

// The keyboard was closed with Back, and now the field is tapped again: the core sees no change, so do it here.
static void keyboard_again(Render *r, const PipeEvent *v, int n)
{
    for (int i = 0; r->typing && i < n; i++)
        if (v[i].type == PIPE_EV_POINTER_UP && v[i].x >= r->field[0] && v[i].x < r->field[2] &&
            v[i].y >= r->field[1] && v[i].y < r->field[3]) {
            java_flag("keyboard", true);
            return;
        }
}

static void frame(Render *r, u64 at)
{
    Screen *s = &r->screen;
    if (at <= r->last_ns) at = r->last_ns + 1;
    r->last_ns = at;
    PipeEvent *events;
    int n = events_take(&droid.events, &events);
    PipeFrame f = {.size = sizeof f, .width = s->width, .height = s->height,
                   .scale = droid_scale(s->form, s->density, s->width, s->height), .inset_l = s->inset[0], .inset_t = s->inset[1],
                   .inset_r = s->inset[2], .inset_b = s->inset[3], .form = s->form, .now_ns = at, .events = events, .n_events = n};
    u64 wait = hostcore_frame(r->core, &f);
    keyboard_again(r, events, n);
    events_drop(events, n);
    r->drawn = true;
    u64 now = now_ns();
    r->due = wait > UINT64_MAX - now ? UINT64_MAX : now + wait;
}

static void present(Render *r)
{
    if (eglSwapBuffers(r->display, r->surface)) return;
    EGLint e = eglGetError();
    if (e == EGL_CONTEXT_LOST) context_again(r);
    else {
        LOGW("lost the surface: EGL error 0x%x", (unsigned)e);
        surface_drop(r);
    }
    r->due = now_ns() + 100 * MS;   // not every vsync: a window that is going away fails until it is gone
}

// Hidden: no picture, but audio may play, and the lock screen's buttons and the end of a video must work.
static void hide(Render *r)
{
    if (r->hidden || !r->drawn) return;
    r->hidden = true;
    events_lift(&droid.events);
    events_push(&droid.events, (PipeEvent){.type = PIPE_EV_SUSPEND});
    frame(r, now_ns());
}

static void take_over(Render *r)
{
    ANativeWindow *old = NULL;
    pthread_mutex_lock(&droid.lock);
    r->screen = droid.screen;
    jobject activity = droid.activity;
    bool changed = r->window_seen != droid.window_wish, show = droid.window && droid.visible;
    u32 seen = droid.window_wish;
    if (changed) {
        old = r->window;
        r->window = droid.window;
        if (r->window) ANativeWindow_acquire(r->window);
    }
    pthread_mutex_unlock(&droid.lock);

    PipeHost *host = hostcore_host(r->core);
    host->native[1] = activity;
    host->native[2] = r->window;
    if (changed) surface_drop(r);
    if (!show || r->screen.width <= 0 || r->screen.height <= 0) hide(r);
    else if (r->hidden) {
        r->hidden = false;
        events_push(&droid.events, (PipeEvent){.type = PIPE_EV_RESUME});
        r->due = 0;
    }
    if (r->screen.hz > 1) hostcore_set_refresh(r->core, (u64)(1e9 / (double)r->screen.hz));
    if (!changed) return;
    if (old) ANativeWindow_release(old);
    r->window_seen = seen, r->due = 0;
    pthread_mutex_lock(&droid.lock);
    droid.window_done = seen;
    pthread_cond_broadcast(&droid.changed);
    pthread_mutex_unlock(&droid.lock);
}

// Waits until there is something to do. Returns true if a wake() or an event was the reason.
static bool rest(u64 until)
{
    u64 now = now_ns();
    int ms = until == UINT64_MAX ? -1 : until <= now ? 0 : (int)MIN((until - now) / MS + 1, UINT64_C(60000));
    if (atomic_load(&droid.woken)) ms = 0;
    ALooper_pollOnce(ms, NULL, NULL, NULL);
    return atomic_exchange(&droid.woken, false);
}

static void loop(Render *r)
{
    u64 calm = 0;            // hidden: no frame before this
    bool pending = false;    // hidden: somebody asked for one
    while (!atomic_load(&droid.quit)) {
        take_over(r);
        if (!r->hidden && r->window && r->screen.width > 0 && surface_make(r)) {
            // Sleep until the core is due, then wait for the display's next refresh and draw exactly then.
            if (r->due <= now_ns() + 2 * MS) ask_vsync(r);
            if (rest(r->asked ? UINT64_MAX : r->due)) r->due = 0;
            if (r->vsync) {
                r->vsync = false;
                take_over(r);
                if (r->hidden || !surface_make(r)) continue;
                if (r->due > now_ns() + 2 * MS) continue;
                frame(r, r->vsync_ns);
                present(r);
            }
            continue;
        }
        // Without a picture a few calls per second are plenty, and none at all if nothing plays.
        bool plays = atomic_load(&droid.playing);
        u64 next = !r->drawn || !plays ? UINT64_MAX : pending ? calm : MAX(r->due, calm + 750 * MS);
        pending |= rest(next);
        r->vsync = false;
        if (!r->drawn || !r->hidden || atomic_load(&droid.quit)) continue;
        bool time = plays && now_ns() >= (pending ? calm : MAX(r->due, calm + 750 * MS));
        if (!events_urgent(&droid.events) && !time) continue;
        frame(r, now_ns());
        pending = false, calm = now_ns() + 250 * MS;
    }
}

// ---- start and end ----
static void *unpack_main(void *unused)
{
    (void)unused;
    char err[256] = "no assets/runtime.zip";
    AAsset *a = AAssetManager_open(droid.assets, "runtime.zip", AASSET_MODE_BUFFER);
    const void *p = a ? AAsset_getBuffer(a) : NULL;
    u64 start = now_ns();
    if (p && runtime_install(p, (size_t)AAsset_getLength64(a), droid.files, droid.stamp, &droid.unpack_stop, err, sizeof err))
        LOGI("runtime ready after %llu ms", (unsigned long long)((now_ns() - start) / MS));
    else
        LOGE("runtime: %s", err);
    if (a) AAsset_close(a);
    return NULL;
}

static void run(Render *r)
{
    Thread unpack = {0};
    if (*droid.runtime) thread_start(&unpack, "pipe-unpack", unpack_main, NULL);
    char err[256] = "OpenGL ES is missing";
    r->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    r->clock = AChoreographer_getInstance();
    Buf core = {0};
    buf_fmt(&core, "%s/libpipecore.so", droid.libs);
    char language[3] = "";
    if (r->clock && eglInitialize(r->display, NULL, NULL) && context_make(r)) {
        PipeHost h = {.self = r, .platform = PLATFORM, .data_dir = droid.data, .cache_dir = droid.cache,
                      .runtime_dir = droid.runtime, .exec_dir = droid.libs, .host_build = PIPE_HOST_BUILD, .gles = 1,
                      .wake = on_wake, .log = on_log, .gl_proc = gl_proc, .set_title = set_title,
                      .set_fullscreen = set_fullscreen, .is_fullscreen = is_fullscreen, .text_input = text_input,
                      .set_clipboard = set_clipboard, .get_clipboard = get_clipboard, .open_url = open_url,
                      .keep_awake = keep_awake, .quit = on_quit,
                      .native = {droid.vm, droid.activity, NULL, droid.assets}, .language = system_language(language), .haptic = haptic,
                      .now_playing = now_playing};
        r->core = hostcore_init(&h, &(HostCoreOptions){.bundled_core = core.p}, err, sizeof err);
    }
    if (r->core) {
        loop(r);
        hostcore_shutdown(r->core);
    } else {
        LOGE("cannot start: %s", err);
        java_text("failed", err);
    }
    buf_free(&core);
    atomic_store(&droid.unpack_stop, true);
    thread_join(&unpack);
}

void *droid_main(void *unused)
{
    (void)unused;
    Render r = {.surface = EGL_NO_SURFACE, .nothing = EGL_NO_SURFACE, .context = EGL_NO_CONTEXT, .due = 0};
    java_attach();
    setpriority(PRIO_PROCESS, 0, -8);        // what Android gives to threads that draw
    ALooper *looper = ALooper_prepare(0);
    ALooper_acquire(looper);
    pthread_mutex_lock(&droid.lock);
    droid.looper = looper;
    pthread_mutex_unlock(&droid.lock);
    run(&r);
    // Java's switches describe the core that is gone.
    java_flag("awake", false), java_flag("keyboard", false), java_flag("fullscreen", false);
    if (!atomic_load(&droid.told)) java_flag("finish", r.core != NULL);
    if (r.display != EGL_NO_DISPLAY) context_drop(&r);
    if (r.window) ANativeWindow_release(r.window);
    free(r.clipboard);
    pthread_mutex_lock(&droid.lock);
    droid.looper = NULL, droid.running = false;
    pthread_cond_broadcast(&droid.changed);
    pthread_mutex_unlock(&droid.lock);
    ALooper_release(looper);
    java_detach();
    return NULL;
}
