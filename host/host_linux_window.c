// Included by host_linux.c. Creates the X11 window and dispatches native events.
#ifdef PIPE_LINUX_MAIN
static void root_message_linux(Linux *w, Atom type, long a, long b, long c)
{
    XEvent msg = {.xclient = {.type = ClientMessage, .window = w->window,
                 .message_type = type, .format = 32, .data.l = {a, b, c, 0, 0}}};
    w->x.XSendEvent(w->display, w->root, False, SubstructureRedirectMask | SubstructureNotifyMask, &msg);
    w->x.XFlush(w->display);
}

static void raise_linux(Linux *w)
{
    w->x.XMapRaised(w->display, w->window);
    root_message_linux(w, w->atoms[A_ACTIVE], 1, CurrentTime, 0);
}

static void title_linux(PipeHost *host, const char *title)
{
    Linux *w = host->self;
    size_t n = strnlen(title, 4096);
    w->x.XChangeProperty(w->display, w->window, w->atoms[A_NAME], w->atoms[A_UTF8],
                         8, PropModeReplace, (const unsigned char *)title, (int)n);
    char legacy[4097];
    scopy(legacy, sizeof(legacy), title);
    w->x.XStoreName(w->display, w->window, legacy);
}

static void fullscreen_linux(PipeHost *host, int on)
{
    Linux *w = host->self;
    bool wanted = on != 0;
    bool current = w->fullscreen_pending ? w->fullscreen_requested : w->fullscreen;
    if (current == wanted) return;
    if (!w->mapped) {
        w->x.XChangeProperty(w->display, w->window, w->atoms[A_STATE], XA_ATOM, 32,
                             PropModeReplace, (const unsigned char *)&w->atoms[A_FULLSCREEN], wanted);
        w->fullscreen = wanted;
        return;
    }
    w->fullscreen_pending = true;
    w->fullscreen_requested = wanted;
    root_message_linux(w, w->atoms[A_STATE], wanted, (long)w->atoms[A_FULLSCREEN], 0);
}

static int is_fullscreen_linux(PipeHost *host)
{
    Linux *w = host->self;
    return w->fullscreen;
}

static void text_input_linux(PipeHost *host, int on, float x, float y, float width, float height)
{
    Linux *w = host->self;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    // The IC also handles compose sequences outside editable fields.
    w->text_on = on != 0;
}

static void state_linux(Linux *w)
{
    Atom type;
    int format;
    unsigned long count, remaining;
    unsigned char *data = NULL;
    bool fullscreen = false, hidden = false;
    if (w->x.XGetWindowProperty(w->display, w->window, w->atoms[A_STATE], 0, 256, False,
                                XA_ATOM, &type, &format, &count, &remaining, &data) == Success &&
        type == XA_ATOM && format == 32) {
        const Atom *state = (const Atom *)data;
        for (unsigned long i = 0; i < count; ++i) {
            fullscreen |= state[i] == w->atoms[A_FULLSCREEN];
            hidden |= state[i] == w->atoms[A_HIDDEN];
        }
    }
    if (data) w->x.XFree(data);
    w->fullscreen = fullscreen;
    if (w->fullscreen_requested == fullscreen) w->fullscreen_pending = false;
    w->wm_hidden = hidden;
    w->dirty = true;
}

static void event_linux(Linux *w, XEvent *event)
{
    if (clipboard_event_linux(w, event)) return;
    if (w->x.XFilterEvent(event, None)) return;
    switch (event->type) {
    case ClientMessage:
        if (event->xclient.message_type == w->atoms[A_WM_PROTOCOLS] &&
            (Atom)event->xclient.data.l[0] == w->atoms[A_DELETE]) w->quit = true;
        break;
    case DestroyNotify:
        if (event->xdestroywindow.window == w->window) w->quit = true;
        break;
    case MapNotify:
        w->mapped = true;
        w->obscured = false;
        w->dirty = true;
        break;
    case UnmapNotify:
        w->mapped = false;
        w->dirty = true;
        break;
    case VisibilityNotify:
        w->obscured = event->xvisibility.state == VisibilityFullyObscured;
        w->dirty = true;
        break;
    case ConfigureNotify:
        w->width = event->xconfigure.width;
        w->height = event->xconfigure.height;
        w->dirty = true;
        break;
    case Expose:
        w->dirty = true;
        break;
    case PropertyNotify:
        if (event->xproperty.window == w->window && event->xproperty.atom == w->atoms[A_STATE])
            state_linux(w);
        break;
    case FocusIn:
    case FocusOut: {
        if (event->xfocus.mode == NotifyGrab || event->xfocus.mode == NotifyUngrab ||
            event->xfocus.detail == NotifyInferior) break;
        bool focused = event->type == FocusIn;
        if (focused == w->focused) break;
        w->focused = focused;
        if (focused) {
            if (w->ic) w->x.XSetICFocus(w->ic);
        } else {
            if (w->ic) w->x.XUnsetICFocus(w->ic);
            cancel_input_linux(w);
        }
        enqueue_linux(w, (PipeEvent){.type = focused ? PIPE_EV_FOCUS : PIPE_EV_BLUR});
        break;
    }
    case MappingNotify:
        w->x.XRefreshKeyboardMapping(&event->xmapping);
        break;
    case KeyPress: case KeyRelease:
        keyboard_linux(w, &event->xkey);
        break;
    case ButtonPress: case ButtonRelease:
        if (!w->xi_pointer) mouse_linux(w, event->type == ButtonPress ? PIPE_EV_POINTER_DOWN :
                                        PIPE_EV_POINTER_UP, event->xbutton.button,
                                        (float)event->xbutton.x, (float)event->xbutton.y,
                                        modifiers_linux(event->xbutton.state));
        break;
    case MotionNotify:
        if (!w->xi_pointer) mouse_linux(w, PIPE_EV_POINTER_MOVE, 0, (float)event->xmotion.x,
                                        (float)event->xmotion.y, modifiers_linux(event->xmotion.state));
        break;
    case GenericEvent:
        xi_event_linux(w, &event->xcookie);
        break;
    default:
        break;
    }
}

static float number_linux(const char *s, float fallback, bool resource)
{
    if (!s || !*s) return fallback;
    char *end;
    float value = strtof(s, &end);
    bool complete = !*end || (resource && (*end == '\n' || *end == '\r' || *end == ' ' || *end == '\t'));
    return end != s && complete && isfinite(value) && value >= 0.25f && value <= 16 ? value : fallback;
}

static void settings_linux(Linux *w)
{
    const char *resources = w->x.XResourceManagerString(w->display);
    float scale = 1;
    while (resources && *resources) {
        if (!strncmp(resources, "Xft.dpi:", 8)) {
            const char *dpi = resources + 8;
            size_t n = strcspn(dpi, "\n");
            char value[64];
            if (n < sizeof(value)) {
                memcpy(value, dpi, n);
                value[n] = 0;
                char *end;
                float pixels = strtof(value, &end);
                if (end != value && isfinite(pixels) && pixels >= 24 && pixels <= 1536)
                    scale = pixels / 96;
            }
            break;
        }
        resources = strchr(resources, '\n');
        if (resources) ++resources;
    }
    scale = number_linux(getenv("GDK_SCALE"), scale, false);
    w->scale = number_linux(getenv("PIPE_SCALE"), scale, false);
    w->width = (int)(1000 * w->scale + 0.5f);
    w->height = (int)(640 * w->scale + 0.5f);
    const char *size = getenv("PIPE_SIZE");
    if (size) {
        Str dimensions = str(size), width = str_cut(&dimensions, 'x');
        i64 x, y;
        if (str_i64(width, &x) && str_i64(dimensions, &y) && x >= 1 && y >= 1 &&
            x <= 16384 && y <= 16384) {
            w->width = (int)x;
            w->height = (int)y;
        }
    }
    const char *form = getenv("PIPE_FORM");
    if (form && !strcmp(form, "tv")) w->form = PIPE_FORM_TV;
    if (form && !strcmp(form, "touch")) w->form = PIPE_FORM_TOUCH;
}

static void icon_linux(Linux *w)
{
    unsigned long pixels[2 + 32 * 32] = {32, 32};
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            bool play = x >= 11 && x <= 23 && abs(2 * y - 31) <= 23 - x;
            if (x >= 2 && x < 30 && y >= 2 && y < 30)
                pixels[2 + y * 32 + x] = play ? 0xfff8fbff : 0xff244454;
        }
    }
    w->x.XChangeProperty(w->display, w->window, w->atoms[A_ICON], XA_CARDINAL, 32,
                         PropModeReplace, (const unsigned char *)pixels, COUNT(pixels));
    w->x.XSetIconName(w->display, w->window, "pipe");
}

static bool open_window_linux(Linux *w)
{
    w->xlib = dlopen("libX11.so.6", RTLD_LOCAL | RTLD_NOW);
    if (!w->xlib) return false;
#define LOAD_X(fn) if (!LOAD(w->x.fn, w->xlib, #fn)) return false;
    X_FUNCTIONS(LOAD_X)
#undef LOAD_X
    setlocale(LC_CTYPE, "");
    w->display = w->x.XOpenDisplay(NULL);
    if (!w->display) return false;
    int fd = ConnectionNumber(w->display);
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return false;
    w->x.XSetErrorHandler(x_error_linux);
    w->screen = DefaultScreen(w->display);
    w->root = RootWindow(w->display, w->screen);
    settings_linux(w);
    if (!open_egl_linux(w)) {
        close_gl_linux(w);
        destroy_window_linux(w);
        if (!open_glx_linux(w)) return false;
    }
    for (int i = 0; i < A_COUNT; ++i) w->atoms[i] = w->x.XInternAtom(w->display, atom_names[i], False);
    XClassHint class_hint = {.res_name = "pipe", .res_class = "pipe"};
    w->x.XSetClassHint(w->display, w->window, &class_hint);
    w->x.XSetWMProtocols(w->display, w->window, &w->atoms[A_DELETE], 1);
    title_linux(&w->host, "pipe");
    icon_linux(w);
    w->cursor_lib = dlopen("libXcursor.so.1", RTLD_LOCAL | RTLD_NOW);
    Cursor (*load_cursor)(Display *, const char *);
    if (w->cursor_lib && LOAD(load_cursor, w->cursor_lib, "XcursorLibraryLoadCursor")) {
        w->cursor = load_cursor(w->display, "left_ptr");
        if (w->cursor) w->x.XDefineCursor(w->display, w->window, w->cursor);
    }
    open_xi_linux(w);
    Bool detectable = False;
    w->x.XkbSetDetectableAutoRepeat(w->display, True, &detectable);
    w->detectable = detectable;
    w->x.XSetLocaleModifiers("");
    w->im = w->x.XOpenIM(w->display, NULL, NULL, NULL);
    if (!w->im) {
        w->x.XSetLocaleModifiers("@im=none");
        w->im = w->x.XOpenIM(w->display, NULL, NULL, NULL);
    }
    if (w->im)
        w->ic = w->x.XCreateIC(w->im, XNInputStyle, (XIMStyle)(XIMPreeditNothing | XIMStatusNothing),
                              XNClientWindow, w->window, XNFocusWindow, w->window, NULL);
    if (w->ic) {
        unsigned long filter = 0;
        if (!w->x.XGetICValues(w->ic, XNFilterEvents, &filter, NULL)) {
            XWindowAttributes attrs;
            __typeof__(&XGetWindowAttributes) attributes;
            if (LOAD(attributes, w->xlib, "XGetWindowAttributes") &&
                attributes(w->display, w->window, &attrs))
                w->x.XSelectInput(w->display, w->window, attrs.your_event_mask | (long)filter);
        }
    }
    return true;
}

static void close_window_linux(Linux *w)
{
    if (w->display) {
        if (w->ic) w->x.XDestroyIC(w->ic);
        if (w->im) w->x.XCloseIM(w->im);
        if (w->cursor) w->x.XFreeCursor(w->display, w->cursor);
        close_gl_linux(w);
        destroy_window_linux(w);
        w->x.XCloseDisplay(w->display);
    }
    if (w->cursor_lib) dlclose(w->cursor_lib);
    if (w->xi) dlclose(w->xi);
    if (w->xlib) dlclose(w->xlib);
    free(w->scroll);
}
#endif
