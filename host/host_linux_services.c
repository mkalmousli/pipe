// Included by host_linux.c. Clipboard (both sides, with INCR for long texts), links, screen saver.
#ifdef PIPE_LINUX_MAIN
#define CLIPBOARD_MAX ((size_t)16 << 20)
#define TRANSFER_PIECE ((size_t)64 << 10)
#define CLIPBOARD_WAIT_NS 500000000ull      // for another program to answer; the main thread waits for it
#define TRANSFER_WAIT_NS 5000000000ull      // for a requestor to take the next piece

static void clipboard_set_linux(PipeHost *host, const char *text)
{
    Linux *w = host->self;
    free(w->clipboard);
    w->clipboard = xstrdup(text);
    w->x.XSetSelectionOwner(w->display, w->atoms[A_CLIPBOARD], w->window, CurrentTime);
    w->x.XFlush(w->display);
}

typedef struct { const Linux *w; bool property; } LinuxAwaited;

static Bool awaited_linux(Display *display, XEvent *event, XPointer arg)
{
    (void)display;
    const LinuxAwaited *a = (const LinuxAwaited *)(const void *)arg;
    if (a->property)
        return event->type == PropertyNotify && event->xproperty.window == a->w->window &&
               event->xproperty.atom == a->w->atoms[A_TRANSFER] && event->xproperty.state == PropertyNewValue;
    return event->type == SelectionNotify && event->xselection.requestor == a->w->window;
}

// Other events stay in the queue for the main loop.
static bool await_linux(Linux *w, bool property, XEvent *event)
{
    LinuxAwaited wanted = {w, property};
    u64 until = now_ns() + CLIPBOARD_WAIT_NS;
    for (;;) {
        w->x.XFlush(w->display);
        if (w->x.XCheckIfEvent(w->display, event, awaited_linux, (XPointer)&wanted)) return true;
        if (now_ns() >= until) return false;
        struct pollfd p = {ConnectionNumber(w->display), POLLIN, 0};
        if (poll(&p, 1, timeout_linux(until)) < 0 && errno != EINTR) return false;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
    }
}

// Appends the transfer property to clipboard_read and deletes it, which asks for the next piece.
static bool take_property_linux(Linux *w, Atom *type, size_t *got)
{
    unsigned char *data = NULL;
    unsigned long items = 0, left = 0;
    int format = 0;
    *got = 0;
    if (w->x.XGetWindowProperty(w->display, w->window, w->atoms[A_TRANSFER], 0, (long)(CLIPBOARD_MAX / 4),
                                True, AnyPropertyType, type, &format, &items, &left, &data)) return false;
    bool ok = !left && items <= CLIPBOARD_MAX - w->clipboard_read.n;
    if (ok && format == 8 && *type != w->atoms[A_INCR]) {
        buf_add(&w->clipboard_read, data, items);
        *got = items;
    }
    if (data) w->x.XFree(data);
    return ok;
}

static const char *clipboard_get_linux(PipeHost *host)
{
    Linux *w = host->self;
    Window owner = w->x.XGetSelectionOwner(w->display, w->atoms[A_CLIPBOARD]);
    if (owner == w->window) return w->clipboard ? w->clipboard : "";
    w->clipboard_read.n = 0;
    if (owner == None) return "";
    // Drop what a late answer to an earlier request may have left behind.
    XEvent event;
    LinuxAwaited stale = {w, false};
    while (w->x.XCheckIfEvent(w->display, &event, awaited_linux, (XPointer)&stale)) {}
    stale.property = true;
    w->x.XDeleteProperty(w->display, w->window, w->atoms[A_TRANSFER]);
    while (w->x.XCheckIfEvent(w->display, &event, awaited_linux, (XPointer)&stale)) {}
    w->x.XConvertSelection(w->display, w->atoms[A_CLIPBOARD], w->atoms[A_UTF8], w->atoms[A_TRANSFER],
                           w->window, CurrentTime);
    Atom type = None;
    size_t got = 0;
    bool ok = await_linux(w, false, &event) && event.xselection.property != None;
    // The property's own NewValue event has to go first, or it would be taken for the first INCR piece.
    if (ok) while (w->x.XCheckIfEvent(w->display, &event, awaited_linux, (XPointer)&stale)) {}
    ok = ok && take_property_linux(w, &type, &got);
    if (ok && type == w->atoms[A_INCR])
        do ok = await_linux(w, true, &event) && take_property_linux(w, &type, &got);
        while (ok && got);
    if (!ok) w->clipboard_read.n = 0;
    if (!w->clipboard_read.n) return "";
    w->clipboard_read.p[w->clipboard_read.n] = 0;
    return w->clipboard_read.p;
}

static void end_transfer_linux(Linux *w, LinuxTransfer *t)
{
    w->x.XSelectInput(w->display, t->requestor, NoEventMask);
    buf_free(&t->data);
    *t = (LinuxTransfer){0};
}

static bool start_transfer_linux(Linux *w, const XSelectionRequestEvent *rq, Atom property, size_t n)
{
    if (rq->requestor == w->window) return false;
    for (int i = 0; i < COUNT(w->transfers); ++i) {
        LinuxTransfer *t = &w->transfers[i];
        if (t->requestor) continue;
        *t = (LinuxTransfer){.requestor = rq->requestor, .property = property, .target = rq->target,
                             .deadline = now_ns() + TRANSFER_WAIT_NS};
        buf_add(&t->data, w->clipboard, n);   // a copy: the clipboard may change meanwhile
        w->x.XSelectInput(w->display, rq->requestor, PropertyChangeMask);
        long size = (long)n;
        w->x.XChangeProperty(w->display, rq->requestor, property, w->atoms[A_INCR], 32, PropModeReplace,
                             (const unsigned char *)&size, 1);
        return true;
    }
    return false;
}

static void answer_request_linux(Linux *w, const XSelectionRequestEvent *rq)
{
    XEvent reply = {.xselection = {.type = SelectionNotify, .requestor = rq->requestor,
                    .selection = rq->selection, .target = rq->target, .property = None, .time = rq->time}};
    Atom property = rq->property != None ? rq->property : rq->target;   // old clients leave it out
    bool ok = false;
    if (rq->selection == w->atoms[A_CLIPBOARD] && w->clipboard) {
        size_t n = strlen(w->clipboard);
        if (rq->target == w->atoms[A_TARGETS]) {
            Atom targets[] = {w->atoms[A_TARGETS], w->atoms[A_UTF8]};
            w->x.XChangeProperty(w->display, rq->requestor, property, XA_ATOM, 32, PropModeReplace,
                                 (const unsigned char *)targets, COUNT(targets));
            ok = true;
        } else if (rq->target == w->atoms[A_UTF8]) {
            if (n > TRANSFER_PIECE) ok = start_transfer_linux(w, rq, property, n);
            else {
                w->x.XChangeProperty(w->display, rq->requestor, property, rq->target, 8, PropModeReplace,
                                     (const unsigned char *)w->clipboard, (int)n);
                ok = true;
            }
        }
    }
    if (ok) reply.xselection.property = property;
    w->x.XSendEvent(w->display, rq->requestor, False, NoEventMask, &reply);
}

// Returns true if the event was about the clipboard only.
static bool clipboard_event_linux(Linux *w, XEvent *event)
{
    switch (event->type) {
    case SelectionRequest:
        answer_request_linux(w, &event->xselectionrequest);
        return true;
    case SelectionClear:
        if (event->xselectionclear.selection == w->atoms[A_CLIPBOARD]) {
            free(w->clipboard);
            w->clipboard = NULL;
        }
        return true;
    case SelectionNotify:
        return true;   // an answer that came after we stopped waiting
    case PropertyNotify:
        if (event->xproperty.window == w->window) return false;
        for (int i = 0; i < COUNT(w->transfers); ++i) {
            LinuxTransfer *t = &w->transfers[i];
            if (t->requestor != event->xproperty.window || t->property != event->xproperty.atom ||
                event->xproperty.state != PropertyDelete) continue;
            size_t n = MIN(TRANSFER_PIECE, t->data.n - t->sent);
            w->x.XChangeProperty(w->display, t->requestor, t->property, t->target, 8, PropModeReplace,
                                 (const unsigned char *)t->data.p + t->sent, (int)n);
            t->sent += n;
            t->deadline = now_ns() + TRANSFER_WAIT_NS;
            if (!n) end_transfer_linux(w, t);   // the empty piece is the end mark
            break;
        }
        return true;
    default:
        return false;
    }
}

// Drops transfers whose requestor went silent; returns when to look again.
static u64 clipboard_deadline_linux(Linux *w)
{
    u64 next = UINT64_MAX, now = now_ns();
    for (int i = 0; i < COUNT(w->transfers); ++i) {
        LinuxTransfer *t = &w->transfers[i];
        if (!t->requestor) continue;
        if (now >= t->deadline) end_transfer_linux(w, t);
        else next = MIN(next, t->deadline);
    }
    return next;
}

static void reap_open_linux(Linux *w)
{
    for (int i = 0; i < COUNT(w->open_children); ++i)
        if (w->open_children[i] && waitpid(w->open_children[i], NULL, WNOHANG)) w->open_children[i] = 0;
}

static void open_url_linux(PipeHost *host, const char *url)
{
    Linux *w = host->self;
    if (!url_linux(url)) {
        LOGW("Only web links are opened.");
        return;
    }
    int slot = 0;
    reap_open_linux(w);
    while (slot < COUNT(w->open_children) && w->open_children[slot]) ++slot;
    if (slot == COUNT(w->open_children)) return;
    // The browser must not inherit our blocked signals, and it outlives us in a group of its own.
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t files;
    if (posix_spawnattr_init(&attr)) return;
    if (posix_spawn_file_actions_init(&files)) {
        posix_spawnattr_destroy(&attr);
        return;
    }
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setpgroup(&attr, 0);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDWR, 0);
    posix_spawn_file_actions_adddup2(&files, 0, 1);
    posix_spawn_file_actions_adddup2(&files, 0, 2);
    char program[] = "xdg-open";
    char *link = xstrdup(url);
    char *argv[] = {program, link, NULL};
    pid_t child = 0;
    if (posix_spawnp(&child, program, &files, &attr, argv, environ)) LOGW("xdg-open is not available.");
    else w->open_children[slot] = child;
    free(link);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
}

static void keep_awake_linux(PipeHost *host, int on)
{
    Linux *w = host->self;
    if (w->awake == (on != 0)) return;
    if (!w->xss) {
        w->xss = dlopen("libXss.so.1", RTLD_LOCAL | RTLD_NOW);
        __typeof__(&XScreenSaverQueryExtension) query;
        int event, error;
        if (w->xss && LOAD(query, w->xss, "XScreenSaverQueryExtension") && query(w->display, &event, &error))
            LOAD(w->screensaver_suspend, w->xss, "XScreenSaverSuspend");
    }
    w->awake = on != 0;
    if (!w->screensaver_suspend) return;
    w->screensaver_suspend(w->display, w->awake);
    w->x.XFlush(w->display);
}

// The display is still open; it drops the screen saver hold itself when it closes.
static void close_services_linux(Linux *w)
{
    for (int i = 0; i < COUNT(w->transfers); ++i) buf_free(&w->transfers[i].data);
    free(w->clipboard);
    w->clipboard = NULL;
    buf_free(&w->clipboard_read);
}
#endif
