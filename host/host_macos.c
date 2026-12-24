// AppKit main thread, NSOpenGL context and event wait. Mac owns the window and event queues.
#if defined(__APPLE__)
#define PIPE_MACOS_MAIN
#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>

#include "host_core.h"
#include "macos_objc.h"

#ifndef PIPE_HOST_BUILD
#define PIPE_HOST_BUILD 1u
#endif

typedef struct {
    PipeEvent *items;
    size_t n, cap;
    Arena text;
} MacEvents;

typedef struct {
    Obj identity;
    PipeEvent event;
} MacTouch;

typedef struct {
    PipeHost host;
    HostCore *core;
    void *appkit, *gl;
    Obj app, window, view, context, delegate, workspace_center, wake_event, resize_timer;
    Obj run_mode, tracking_mode, activity, marked;
    MacRect placement, candidate;
    MacRange selection;
    MacUInt windowed_style, windowed_presentation;
    Arena paths;
    MacEvents pending, frame_events;
    char *clipboard;
    MacTouch *contacts;
    size_t contact_count, contact_cap;
    PipeEvent mouse;
    unsigned mouse_buttons, text_mods;
    u64 deadline, refresh;
    int width, height;
    float scale;
    atomic_bool woken;
    bool fullscreen, presentation, suspended, dirty, in_frame, quit;
} Mac;

// Cocoa callbacks run on the application thread and share the only desktop window.
static Mac *active_mac;
static void render_mac(Mac *m);
static void presentation_mac(Mac *m, bool enable);

#include "host_macos_input.c"
#include "host_macos_services.c"

static void wake_mac(PipeHost *host)
{
    Mac *m = host->self;
    if (!atomic_exchange_explicit(&m->woken, true, memory_order_acq_rel)) {
        void *pool = cocoa.pool_push();
        // postEvent is thread-safe. The event and application outlive all core threads.
        SEND(void, (Obj, Sel, Obj, MacBool), m->app, "postEvent:atStart:",
             m->wake_event, (MacBool)false);
        cocoa.pool_pop(pool);
    }
}

static void quit_mac(PipeHost *host)
{
    Mac *m = host->self;
    m->quit = true;
}

static void presentation_mac(Mac *m, bool enable)
{
    if (m->presentation == enable) return;
    if (enable) m->windowed_presentation = GET(MacUInt, m->app, "presentationOptions");
    // Mutually dependent AppKit options: auto-hide Dock and menu bar together.
    m->presentation = enable;
    PUT(MacUInt, m->app, "setPresentationOptions:", enable ? 5ul : m->windowed_presentation);
}

static void geometry_mac(Mac *m)
{
    MacRect bounds, backing;
    RECT0(bounds, m->view, "bounds");
    RECT1(backing, m->view, "convertRectToBacking:", bounds);
    double width = backing.size.width, height = backing.size.height;
    if (width > 0 && width <= INT32_MAX && height > 0 && height <= INT32_MAX) {
        m->width = (int)width;
        m->height = (int)height;
    }
    double scale = GET(double, m->window, "backingScaleFactor");
    if (scale > 0) m->scale = (float)scale;
}

static void refresh_mac(Mac *m)
{
    Obj screen = GET(Obj, m->window, "screen");
    if (!screen) screen = GET(Obj, CLASS("NSScreen"), "mainScreen");
    MacInt hz = 60;
    Sel rate = cocoa.selector("maximumFramesPerSecond");
    if (SEND(MacBool, (Obj, Sel, Sel), screen, "respondsToSelector:", rate)) {
        MacInt reported = GET(MacInt, screen, "maximumFramesPerSecond");
        if (reported > 1) hz = reported;
    }
    m->refresh = 1000000000ull / (u64)hz;
    if (m->core) hostcore_set_refresh(m->core, m->refresh);
}

static bool hidden_mac(Mac *m)
{
    return GET(MacBool, m->app, "isHidden") || !GET(MacBool, m->window, "isVisible") ||
           GET(MacBool, m->window, "isMiniaturized");
}

static void render_mac(Mac *m)
{
    if (!m->core || m->in_frame || m->quit) return;
    if (atomic_exchange_explicit(&m->woken, false, memory_order_acq_rel)) m->dirty = true;
    bool hidden = hidden_mac(m);
    if (hidden && m->suspended) return;
    u64 start = now_ns();
    if (hidden != m->suspended) {
        if (hidden) cancel_mac(m);
        m->suspended = hidden;
        enqueue_mac(m, (PipeEvent){.type = hidden ? PIPE_EV_SUSPEND : PIPE_EV_RESUME});
    }
    if (!m->dirty && start < m->deadline) return;

    m->in_frame = true;
    m->dirty = false;
    if (!hidden) geometry_mac(m);
    ACTION(m->context, "makeCurrentContext");
    if (!hidden) ACTION(m->context, "update");

    MacEvents spare = m->frame_events;
    m->frame_events = m->pending;
    m->pending = spare;
    PipeFrame frame = {.size = sizeof(frame), .width = m->width, .height = m->height,
                       .scale = m->scale, .form = PIPE_FORM_DESKTOP, .now_ns = start,
                       .events = m->frame_events.items, .n_events = (int32_t)m->frame_events.n};
    u64 delay = hostcore_frame(m->core, &frame);
    if (!hidden && !m->quit && !hidden_mac(m))
        ACTION(m->context, "flushBuffer");
    m->frame_events.n = 0;
    arena_reset(&m->frame_events.text);
    m->deadline = delay > UINT64_MAX - start ? UINT64_MAX : start + delay;
    m->in_frame = false;
}

#include "host_macos_window.c"

static Obj next_mac(Mac *m, Obj date)
{
    return SEND(Obj, (Obj, Sel, MacUInt, Obj, Obj, MacBool), m->app,
                "nextEventMatchingMask:untilDate:inMode:dequeue:",
                ULONG_MAX, date, m->run_mode, (MacBool)true);
}

static void loop_mac(Mac *m)
{
    while (!m->quit) {
        void *pool = cocoa.pool_push();
        render_mac(m);
        if (!m->quit) {
            Obj date;
            if ((m->dirty && !m->suspended) || (!m->suspended && m->deadline <= now_ns())) {
                date = GET(Obj, CLASS("NSDate"), "distantPast");
            } else if (m->suspended || m->deadline == UINT64_MAX) {
                date = GET(Obj, CLASS("NSDate"), "distantFuture");
            } else {
                u64 now = now_ns();
                double remaining = m->deadline > now ? (double)(m->deadline - now) / 1e9 : 0;
                date = SEND(Obj, (Obj, Sel, double), CLASS("NSDate"), "dateWithTimeIntervalSinceNow:", remaining);
            }
            Obj event = next_mac(m, date);
            Obj past = GET(Obj, CLASS("NSDate"), "distantPast");
            for (unsigned i = 0; event && !m->quit; ++i) {
                if (event != m->wake_event && !media_mac(m, event))
                    PUT(Obj, m->app, "sendEvent:", event);
                if (i == 127) break;
                event = next_mac(m, past);
            }
            ACTION(m->app, "updateWindows");
        }
        cocoa.pool_pop(pool);
    }
}

static void close_mac(Mac *m)
{
    if (m->core) {
        ACTION(m->context, "makeCurrentContext");
        hostcore_shutdown(m->core);
        m->core = NULL;
    }
    keep_awake_mac(&m->host, 0);
    presentation_mac(m, false);
    ACTION(m->resize_timer, "invalidate");
    ACTION(m->resize_timer, "release");
    if (m->delegate) PUT(Obj, m->workspace_center, "removeObserver:", m->delegate);
    PUT(Obj, m->app, "setDelegate:", NULL);
    PUT(Obj, m->window, "setDelegate:", NULL);
    PUT(Obj, m->window, "orderOut:", NULL);
    if (m->context) {
        ACTION(CLASS("NSOpenGLContext"), "clearCurrentContext");
        ACTION(m->context, "clearDrawable");
    }
    ACTION(m->window, "close");
    ACTION(m->window, "release");
    ACTION(m->view, "release");
    ACTION(m->delegate, "release");
    ACTION(m->wake_event, "release");
    ACTION(m->run_mode, "release");
    ACTION(m->tracking_mode, "release");
    unmark_mac(NULL, NULL);
    while (m->contact_count) remove_touch_mac(m, m->contact_count - 1);
    free(m->contacts);
    free(m->clipboard);
    free(m->pending.items);
    free(m->frame_events.items);
    arena_free(&m->pending.text);
    arena_free(&m->frame_events.text);
    arena_free(&m->paths);
}

int main(int argc, char **argv)
{
    Mac m = {.deadline = UINT64_MAX, .dirty = true, .scale = 1};
    atomic_init(&m.woken, false);
    active_mac = &m;
#if defined(__aarch64__)
    const char *platform = "macos-aarch64";
#else
    const char *platform = "macos-x86_64";
#endif
    m.host = (PipeHost){.self = &m, .platform = platform, .host_build = PIPE_HOST_BUILD,
                        .wake = wake_mac, .gl_proc = gl_proc_mac, .set_title = title_mac,
                        .set_fullscreen = fullscreen_mac, .is_fullscreen = is_fullscreen_mac,
                        .text_input = text_input_mac, .set_clipboard = clipboard_set_mac,
                        .get_clipboard = clipboard_get_mac, .open_url = open_url_mac,
                        .keep_awake = keep_awake_mac, .quit = quit_mac};
    if (!load_cocoa(&m)) {
        fputs("pipe: could not load AppKit and OpenGL\n", stderr);
        return 1;
    }
    void *pool = cocoa.pool_push();
    char err[512] = "Could not initialize the application directories, window or OpenGL 2.1.";
    if (paths_mac(&m) && window_open_mac(&m)) {
        const char *bundled = arena_fmt(&m.paths, "%s%s%s", m.host.exec_dir,
                                        strcmp(m.host.exec_dir, "/") == 0 ? "" : "/", PIPE_CORE_FILE);
        HostCoreOptions options = {.bundled_core = bundled, .frame_ns = m.refresh};
        m.core = hostcore_init(&m.host, &options, err, sizeof(err));
    }
    int status = m.core ? 0 : 1;
    if (m.core) {
        if (argc > 1 && argv[1][0] && strncmp(argv[1], "-psn_", 5) != 0)
            enqueue_mac(&m, (PipeEvent){.type = PIPE_EV_OPEN_URL, .text = argv[1]});
        PUT(Obj, m.window, "makeKeyAndOrderFront:", NULL);
        PUT(MacBool, m.app, "activateIgnoringOtherApps:", true);
        loop_mac(&m);
    } else {
        fprintf(stderr, "pipe: %s\n", err);
    }
    close_mac(&m);
    cocoa.pool_pop(pool);
    active_mac = NULL;
    return status;
}
#endif
