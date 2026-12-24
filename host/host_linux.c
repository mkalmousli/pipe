// Linux/X11 host. Linux owns all handles, paths and queued events until shutdown.
#if defined(__linux__) && !defined(__ANDROID__)
#define PIPE_LINUX_MAIN
#include "host_core.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/XF86keysym.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/scrnsaver.h>
#include <GL/glx.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef PIPE_HOST_BUILD
#define PIPE_HOST_BUILD 1u
#endif

#define X_FUNCTIONS(F) \
    F(XOpenDisplay) F(XCloseDisplay) F(XSetErrorHandler) F(XSync) F(XFlush) \
    F(XCreateWindow) F(XDestroyWindow) F(XCreateColormap) F(XFreeColormap) \
    F(XMapWindow) F(XMapRaised) F(XDestroyIC) F(XCloseIM) F(XOpenIM) F(XCreateIC) \
    F(XSetLocaleModifiers) F(XGetICValues) F(XSetICFocus) F(XUnsetICFocus) F(XFilterEvent) \
    F(XLookupString) F(XLookupKeysym) F(Xutf8LookupString) F(XkbSetDetectableAutoRepeat) \
    F(XPending) F(XNextEvent) F(XPeekEvent) F(XEventsQueued) F(XSelectInput) \
    F(XRefreshKeyboardMapping) F(XGetEventData) F(XFreeEventData) F(XQueryExtension) \
    F(XInternAtom) F(XChangeProperty) F(XDeleteProperty) F(XGetWindowProperty) F(XSendEvent) \
    F(XSetWMProtocols) F(XSetClassHint) F(XSetIconName) F(XStoreName) F(XDefineCursor) F(XFreeCursor) \
    F(XResourceManagerString) F(XGetVisualInfo) F(XFree) F(XSetSelectionOwner) F(XGetSelectionOwner) \
    F(XConvertSelection) F(XCheckIfEvent)
#define DECLARE_X(fn) __typeof__(&fn) fn;
typedef struct { X_FUNCTIONS(DECLARE_X) } LinuxX;
#define LOAD(dst, lib, name) ((dst) = (__typeof__(dst))dlsym((lib), (name)))

typedef struct {
    PipeEvent *items;
    size_t n, cap;
    Arena text;
} LinuxEvents;

enum { A_UTF8, A_WM_PROTOCOLS, A_DELETE, A_NAME, A_STATE, A_FULLSCREEN, A_HIDDEN,
       A_ACTIVE, A_ICON, A_CLIPBOARD, A_TARGETS, A_INCR, A_TRANSFER, A_COUNT };
static const char *const atom_names[A_COUNT] = {
    "UTF8_STRING", "WM_PROTOCOLS", "WM_DELETE_WINDOW", "_NET_WM_NAME", "_NET_WM_STATE",
    "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_HIDDEN", "_NET_ACTIVE_WINDOW", "_NET_WM_ICON",
    "CLIPBOARD", "TARGETS", "INCR", "PIPE_CLIPBOARD"
};

typedef struct {
    void *lib, *gles_lib;
    void *display, *config, *surface, *context;
    void (*(*egl_proc)(const char *))(void);
    int (*egl_current)(void *, void *, void *, void *);
    int (*egl_destroy_surface)(void *, void *);
    int (*egl_destroy_context)(void *, void *);
    int (*egl_terminate)(void *);
    int (*egl_swap)(void *, void *);
    GLXContext glx_context;
    __typeof__(&glXGetProcAddressARB) glx_proc;
    __typeof__(&glXMakeCurrent) glx_current;
    __typeof__(&glXDestroyContext) glx_destroy;
    __typeof__(&glXSwapBuffers) glx_swap;
} LinuxGL;

typedef struct {
    int id, source;
    PipeEvent event;
} LinuxTouch;

typedef struct {
    int source, axis, type;
    double increment, last;
    bool seen;
} LinuxScroll;

typedef struct {
    Window requestor;
    Atom property, target;
    Buf data;
    size_t sent;
    u64 deadline;
} LinuxTransfer;

typedef struct {
    struct sockaddr_un address;
    int dir, lock, listener;
    struct { int fd; u64 until; } clients[16];
} LinuxInstance;

typedef struct {
    u64 ms;
    PipeEvent event;
} LinuxAction;

typedef struct {
    PipeHost host;
    HostCore *core;
    Arena paths;
    LinuxEvents events;
    LinuxX x;
    LinuxGL gl;
    LinuxInstance instance;
    void *xlib, *xi, *cursor_lib, *xss;
    pid_t open_children[16];
    Display *display;
    int screen, width, height, wake_fd, signal_fd, xi_opcode;
    Window root, window;
    Colormap colormap;
    Cursor cursor;
    Atom atoms[A_COUNT];
    XIM im;
    XIC ic;
    bool detectable, text_on, focused, xi_pointer;
    bool mapped, obscured, wm_hidden, fullscreen, fullscreen_requested, fullscreen_pending;
    bool suspended, dirty, quit, failed, awake;
    u32 form;
    float scale;
    u64 start, deadline, last_frame;
    LinuxTouch contacts[31];
    LinuxScroll *scroll;
    size_t n_scroll;
    unsigned buttons;
    PipeEvent mouse;
    int keys[256];
    char *clipboard;
    Buf clipboard_read;
    LinuxTransfer transfers[8];
    __typeof__(&XScreenSaverSuspend) screensaver_suspend;
    LinuxAction *actions;
    size_t n_actions, action;
    u64 shots[256];
    int n_shots, shot;
    bool shot_failed;
    const char *shot_pattern;
} Linux;

static unsigned long x_error_serial;

static int x_error_linux(Display *display, XErrorEvent *error)
{
    (void)display;
    x_error_serial = error->serial;
    return 0;
}

static void enqueue_linux(Linux *w, PipeEvent event)
{
    if (w->events.n == w->events.cap) {
        w->events.cap = w->events.cap ? w->events.cap * 2 : 128;
        w->events.items = xrealloc(w->events.items, mul_size(w->events.cap, sizeof(event)));
    }
    if (event.text) event.text = str_c(&w->events.text, str(event.text));
    w->events.items[w->events.n++] = event;
    w->dirty = true;
}

static int timeout_linux(u64 deadline)
{
    if (deadline == UINT64_MAX) return -1;
    u64 now = now_ns();
    if (deadline <= now) return 0;
    return (int)MIN(1 + (deadline - now - 1) / 1000000, INT_MAX);
}

static u64 after_linux(u64 start, u64 delay)
{
    return delay > UINT64_MAX - start ? UINT64_MAX : start + delay;
}

#include "host_linux_gl.c"
#include "host_linux_input.c"
#include "host_linux_instance.c"
#include "host_linux_services.c"
#include "host_linux_testio.c"
#include "host_linux_window.c"

static void wake_linux(PipeHost *host)
{
    Linux *w = host->self;
    uint64_t value = 1;
    while (write(w->wake_fd, &value, sizeof(value)) < 0 && errno == EINTR) {}
}

static void quit_linux(PipeHost *host)
{
    Linux *w = host->self;
    w->quit = true;
}

static void signals_linux(Linux *w)
{
    struct signalfd_siginfo event;
    while (read(w->signal_fd, &event, sizeof(event)) == sizeof(event)) {
        if (event.ssi_signo == SIGCHLD) {
            // Only reap children launched by this host.
            reap_open_linux(w);
        } else {
            w->quit = true;
        }
    }
}

static void render_linux(Linux *w)
{
    bool hidden = !w->mapped || w->obscured || w->wm_hidden;
    if (hidden && w->suspended) return;
    if (!w->mapped && !w->last_frame) return;
    u64 now = now_ns();
    int shot_end = w->shot;
    while (shot_end < w->n_shots && test_deadline_linux(w, w->shots[shot_end]) <= now)
        ++shot_end;
    if (hidden != w->suspended) {
        if (hidden) cancel_input_linux(w);
        enqueue_linux(w, (PipeEvent){.type = hidden ? PIPE_EV_SUSPEND : PIPE_EV_RESUME});
        w->suspended = hidden;
    }
    if (!w->dirty && now < w->deadline && shot_end == w->shot) return;
    w->dirty = false;
    w->last_frame = now;
    PipeFrame frame = {.size = sizeof(frame), .width = w->width, .height = w->height,
                       .scale = w->scale, .form = w->form, .now_ns = now,
                       .events = w->events.items, .n_events = (int32_t)w->events.n};
    u64 wait = hostcore_frame(w->core, &frame);
    w->events.n = 0;
    arena_reset(&w->events.text);
    if (!hidden && !w->quit) {
        capture_linux(w, shot_end);
        if (!swap_linux(w)) {
            LOGE("Could not present the X11 window.");
            w->failed = w->quit = true;
        }
    }
    // A compositor or software driver may accept swap interval 1 without pacing.
    w->deadline = after_linux(now, wait ? wait : 16666667);
}

static void loop_linux(Linux *w)
{
    w->start = now_ns();
    while (!w->quit) {
        signals_linux(w);
        uint64_t value;
        if (read(w->wake_fd, &value, sizeof(value)) == sizeof(value)) w->dirty = true;
        accept_linux(w);
        for (int i = 0; i < 128 && w->x.XPending(w->display) && !w->quit; ++i) {
            XEvent event;
            w->x.XNextEvent(w->display, &event);
            event_linux(w, &event);
        }
        run_script_linux(w);
        if (!w->quit) render_linux(w);
        if (w->quit) break;
        w->x.XFlush(w->display);
        if (w->x.XEventsQueued(w->display, QueuedAlready)) continue;
        bool visible = w->mapped && !w->obscured && !w->wm_hidden;
        u64 next = visible ? w->deadline : UINT64_MAX;
        if (w->action < w->n_actions)
            next = MIN(next, test_deadline_linux(w, w->actions[w->action].ms));
        if (visible && w->shot < w->n_shots)
            next = MIN(next, test_deadline_linux(w, w->shots[w->shot]));
        next = MIN(next, clipboard_deadline_linux(w));
        struct pollfd fds[4 + COUNT(w->instance.clients)] = {
            {ConnectionNumber(w->display), POLLIN, 0}, {w->wake_fd, POLLIN, 0},
            {w->signal_fd, POLLIN, 0}, {w->instance.listener, POLLIN, 0}
        };
        for (int i = 0; i < COUNT(w->instance.clients); ++i) {
            fds[4 + i] = (struct pollfd){w->instance.clients[i].fd, POLLIN, 0};
            if (fds[4 + i].fd >= 0) next = MIN(next, w->instance.clients[i].until);
        }
        if (poll(fds, COUNT(fds), timeout_linux(next)) < 0 && errno != EINTR) {
            LOGE("Could not wait for Linux host events.");
            w->failed = w->quit = true;
        } else if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            LOGE("The X11 connection closed.");
            _Exit(1);
        }
    }
}

static void close_linux(Linux *w)
{
    if (w->core) hostcore_shutdown(w->core);
    close_testio_linux(w);
    close_services_linux(w);
    close_window_linux(w);
    close_instance_linux(&w->instance);
    if (w->wake_fd >= 0) close(w->wake_fd);
    if (w->signal_fd >= 0) close(w->signal_fd);
    free(w->events.items);
    arena_free(&w->events.text);
    arena_free(&w->paths);
}

int main(int argc, char **argv)
{
#if defined(__aarch64__)
    const char *platform = "linux-aarch64";
#elif defined(__x86_64__)
    const char *platform = "linux-x86_64";
#elif defined(__i386__)
    const char *platform = "linux-x86";
#elif defined(__arm__)
    const char *platform = "linux-arm";
#elif defined(__riscv) && __riscv_xlen == 64
    const char *platform = "linux-riscv64";
#else
    const char *platform = "linux";
#endif
    Linux w = {.wake_fd = -1, .signal_fd = -1, .dirty = true, .scale = 1,
               .instance = {.dir = -1, .lock = -1, .listener = -1}};
    for (int i = 0; i < COUNT(w.instance.clients); ++i) w.instance.clients[i].fd = -1;
    w.host = (PipeHost){.self = &w, .platform = platform, .host_build = PIPE_HOST_BUILD,
        .wake = wake_linux, .quit = quit_linux, .gl_proc = gl_proc_linux,
        .set_title = title_linux, .set_fullscreen = fullscreen_linux,
        .is_fullscreen = is_fullscreen_linux, .text_input = text_input_linux,
        .set_clipboard = clipboard_set_linux, .get_clipboard = clipboard_get_linux,
        .open_url = open_url_linux, .keep_awake = keep_awake_linux};
    const char *url = argc > 1 ? argv[1] : "";
    if (*url && !url_linux(url)) {
        LOGE("Expected an HTTP or HTTPS URL.");
        return 1;
    }
    char err[512] = "Could not initialize the Linux application directories.";
    int status = 1;
    if (!paths_linux(&w)) goto done;
    int instance = start_instance_linux(&w, url);
    if (instance == 0) {
        close_linux(&w);
        return 0;
    }
    scopy(err, sizeof(err), "Could not establish the per-directory Linux instance.");
    if (instance < 0) goto done;
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGCHLD);
    scopy(err, sizeof(err), "Could not initialize Linux event descriptors.");
    if (pthread_sigmask(SIG_BLOCK, &signals, NULL)) goto done;
    w.signal_fd = signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC);
    w.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (w.signal_fd < 0 || w.wake_fd < 0) goto done;
    scopy(err, sizeof(err), "Could not initialize Linux test settings.");
    if (!testio_linux(&w)) goto done;
    scopy(err, sizeof(err), "Could not initialize an X11 window with EGL or GLX.");
    if (!open_window_linux(&w)) goto done;
    HostCoreOptions options = {.bundled_core = join_linux(&w, w.host.exec_dir, PIPE_CORE_FILE)};
    w.core = hostcore_init(&w.host, &options, err, sizeof(err));
    if (!w.core) goto done;
    if (*url) enqueue_linux(&w, (PipeEvent){.type = PIPE_EV_OPEN_URL, .text = url});
    w.x.XMapWindow(w.display, w.window);
    loop_linux(&w);
    status = w.failed ? 1 : 0;
done:
    if (!w.core) LOGE("%s", err);
    close_linux(&w);
    return status || w.shot_failed;
}
#endif
