// Private to host_macos.c. AppKit window, GL view and application callbacks.
#ifdef PIPE_MACOS_MAIN

enum {
    CocoaWindowTitled = 1, CocoaWindowClosable = 2,
    CocoaWindowMiniaturizable = 4, CocoaWindowResizable = 8,
    CocoaBackingBuffered = 2, CocoaAppRegular = 0, CocoaAppDefined = 15,
    GLDoubleBuffer = 5, GLColorSize = 8, GLAlphaSize = 11, GLAccelerated = 73,
    GLProfile = 99, GLProfileLegacy = 0x1000, GLSwapInterval = 222
};

static MacBool yes_mac(Obj self, Sel method)
{
    (void)self;
    (void)method;
    return true;
}

static void draw_mac(Obj self, Sel method, MacRect dirty)
{
    (void)self;
    (void)method;
    (void)dirty;
    active_mac->dirty = true;
    if (GET(MacBool, active_mac->view, "inLiveResize")) render_mac(active_mac);
    else if (active_mac->core) wake_mac(&active_mac->host);
}

static void layout_mac(Obj self, Sel method, Obj note)
{
    (void)self;
    (void)method;
    (void)note;
    Mac *m = active_mac;
    m->dirty = true;
    if (GET(MacBool, m->view, "inLiveResize")) render_mac(m);
    else if (m->core) wake_mac(&m->host);
}

static void screen_mac(Obj self, Sel method, Obj note)
{
    refresh_mac(active_mac);
    layout_mac(self, method, note);
}

static void focus_mac(Obj self, Sel method, Obj note)
{
    (void)self;
    (void)method;
    (void)note;
    Mac *m = active_mac;
    if (m->fullscreen) presentation_mac(m, true);
    enqueue_mac(m, (PipeEvent){.type = PIPE_EV_FOCUS});
    if (m->core) wake_mac(&m->host);
}

static void blur_mac(Obj self, Sel method, Obj note)
{
    (void)self;
    (void)note;
    Mac *m = active_mac;
    presentation_mac(m, false);
    cancel_mac(m);
    unmark_mac(m->view, method);
    enqueue_mac(m, (PipeEvent){.type = PIPE_EV_BLUR});
    if (m->core) wake_mac(&m->host);
}

static void power_mac(Obj self, Sel method, Obj note)
{
    if (!pthread_main_np()) {
        SEND(void, (Obj, Sel, Sel, Obj, MacBool), self,
             "performSelectorOnMainThread:withObject:waitUntilDone:", method, note, (MacBool)false);
        return;
    }
    Mac *m = active_mac;
    bool sleep = method == cocoa.selector("pipeWillSleep:");
    if (sleep) cancel_mac(m);
    if (!m->suspended)
        enqueue_mac(m, (PipeEvent){.type = sleep ? PIPE_EV_SUSPEND : PIPE_EV_RESUME});
    wake_mac(&m->host);
}

static MacBool window_close_mac(Obj self, Sel method, Obj sender)
{
    (void)self;
    (void)method;
    (void)sender;
    active_mac->quit = true;
    return false;
}

static MacUInt terminate_mac(Obj self, Sel method, Obj sender)
{
    (void)window_close_mac(self, method, sender);
    if (active_mac->wake_event) wake_mac(&active_mac->host);
    return 0; // Main exits after draining the GL owner and core threads.
}

static void resize_tick_mac(Obj self, Sel method, Obj timer)
{
    (void)self;
    (void)method;
    (void)timer;
    render_mac(active_mac);
}

static void resize_start_mac(Obj self, Sel method, Obj note)
{
    (void)method;
    (void)note;
    Mac *m = active_mac;
    if (m->resize_timer) return;
    Obj timer = SEND(Obj, (Obj, Sel, double, Obj, Sel, Obj, MacBool), CLASS("NSTimer"),
                     "timerWithTimeInterval:target:selector:userInfo:repeats:",
                     0.01, self, cocoa.selector("pipeResizeTick:"), NULL, (MacBool)true);
    m->resize_timer = GET(Obj, timer, "retain");
    Obj run_loop = GET(Obj, CLASS("NSRunLoop"), "mainRunLoop");
    SEND(void, (Obj, Sel, Obj, Obj), run_loop, "addTimer:forMode:", timer, m->tracking_mode);
}

static void resize_end_mac(Obj self, Sel method, Obj note)
{
    Mac *m = active_mac;
    ACTION(m->resize_timer, "invalidate");
    ACTION(m->resize_timer, "release");
    m->resize_timer = NULL;
    layout_mac(self, method, note);
}

static bool classes_mac(Class *window, Class *view, Class *delegate)
{
    *window = cocoa.allocate_class(cocoa.get_class("NSWindow"), "PipeMainWindow", 0);
    *view = cocoa.allocate_class(cocoa.get_class("NSOpenGLView"), "PipeVideoView", 0);
    *delegate = cocoa.allocate_class(cocoa.get_class("NSObject"), "PipeAppDelegate", 0);
    if (!*window || !*view || !*delegate) return false;
    Class cls = *window;
    if (!METHOD("canBecomeKeyWindow", yes_mac, MAC_BOOL_ENCODING "@:") ||
        !METHOD("canBecomeMainWindow", yes_mac, MAC_BOOL_ENCODING "@:")) return false;
    cls = *view;
    if (!view_input_mac(cls) ||
        !METHOD("isFlipped", yes_mac, MAC_BOOL_ENCODING "@:") ||
        !METHOD("acceptsFirstResponder", yes_mac, MAC_BOOL_ENCODING "@:") ||
        !METHOD("drawRect:", draw_mac, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}")) return false;
    cls = *delegate;
    if (!METHOD("windowShouldClose:", window_close_mac, MAC_BOOL_ENCODING "@:@") ||
        !METHOD("applicationShouldTerminate:", terminate_mac, "Q@:@") ||
        !METHOD("windowDidResize:", layout_mac, "v@:@") ||
        !METHOD("windowDidChangeBackingProperties:", layout_mac, "v@:@") ||
        !METHOD("windowDidChangeScreen:", screen_mac, "v@:@") ||
        !METHOD("windowDidBecomeKey:", focus_mac, "v@:@") ||
        !METHOD("windowDidResignKey:", blur_mac, "v@:@") ||
        !METHOD("applicationDidHide:", layout_mac, "v@:@") ||
        !METHOD("applicationDidUnhide:", layout_mac, "v@:@") ||
        !METHOD("windowDidMiniaturize:", layout_mac, "v@:@") ||
        !METHOD("windowDidDeminiaturize:", layout_mac, "v@:@") ||
        !METHOD("windowWillStartLiveResize:", resize_start_mac, "v@:@") ||
        !METHOD("windowDidEndLiveResize:", resize_end_mac, "v@:@") ||
        !METHOD("pipeResizeTick:", resize_tick_mac, "v@:@") ||
        !METHOD("pipeWillSleep:", power_mac, "v@:@") ||
        !METHOD("pipeDidWake:", power_mac, "v@:@")) return false;
    cocoa.register_class(*window);
    cocoa.register_class(*view);
    cocoa.register_class(*delegate);
    return true;
}

static void menu_mac(Mac *m)
{
    Obj root = GET(Obj, CLASS("NSMenu"), "new");
    Obj item = GET(Obj, CLASS("NSMenuItem"), "new");
    Obj menu = GET(Obj, CLASS("NSMenu"), "new");
    SEND(Obj, (Obj, Sel, Obj, Sel, Obj), menu, "addItemWithTitle:action:keyEquivalent:",
         string_mac("Quit pipe"), cocoa.selector("terminate:"), string_mac("q"));
    PUT(Obj, item, "setSubmenu:", menu);
    PUT(Obj, root, "addItem:", item);
    PUT(Obj, m->app, "setMainMenu:", root);
    ACTION(menu, "release");
    ACTION(item, "release");
    ACTION(root, "release");
}

static void observe_mac(Mac *m, const char *notification, const char *method)
{
    SEND(void, (Obj, Sel, Obj, Sel, Obj, Obj), m->workspace_center,
         "addObserver:selector:name:object:", m->delegate, cocoa.selector(method),
         string_mac(notification), NULL);
}

static bool window_open_mac(Mac *m)
{
    Class window, view, delegate;
    if (!classes_mac(&window, &view, &delegate)) return false;
    m->app = GET(Obj, CLASS("NSApplication"), "sharedApplication");
    if (!SEND(MacBool, (Obj, Sel, MacInt), m->app, "setActivationPolicy:", (MacInt)CocoaAppRegular))
        return false;
    m->delegate = GET(Obj, (Obj)delegate, "new");
    PUT(Obj, m->app, "setDelegate:", m->delegate);
    menu_mac(m);
    ACTION(m->app, "finishLaunching");

    MacRect rect = {{0, 0}, {1000, 640}};
    MacUInt style = CocoaWindowTitled | CocoaWindowClosable | CocoaWindowMiniaturizable | CocoaWindowResizable;
    m->window = SEND(Obj, (Obj, Sel, MacRect, MacUInt, MacUInt, MacBool), GET(Obj, (Obj)window, "alloc"),
                     "initWithContentRect:styleMask:backing:defer:", rect,
                     style, (MacUInt)CocoaBackingBuffered, (MacBool)false);
    if (!m->window) return false;
    PUT(MacBool, m->window, "setReleasedWhenClosed:", false);
    PUT(MacBool, m->window, "setAcceptsMouseMovedEvents:", true);
    PUT(Obj, m->window, "setDelegate:", m->delegate);
    PUT(Obj, m->window, "setTitle:", string_mac("pipe"));
    ACTION(m->window, "center");

    const uint32_t attributes[] = {GLDoubleBuffer, GLColorSize, 24, GLAlphaSize, 8,
                                   GLAccelerated, GLProfile, GLProfileLegacy, 0};
    Obj pixel = SEND(Obj, (Obj, Sel, const uint32_t *), GET(Obj, CLASS("NSOpenGLPixelFormat"), "alloc"),
                     "initWithAttributes:", attributes);
    if (!pixel) return false;
    m->view = SEND(Obj, (Obj, Sel, MacRect, Obj), GET(Obj, (Obj)view, "alloc"),
                   "initWithFrame:pixelFormat:", rect, pixel);
    ACTION(pixel, "release");
    if (!m->view) return false;
    PUT(MacBool, m->view, "setWantsBestResolutionOpenGLSurface:", true);
    PUT(MacUInt, m->view, "setAllowedTouchTypes:", 1ul); // Touchscreen input, including contact identity.
    PUT(Obj, m->window, "setContentView:", m->view);
    (void)SEND(MacBool, (Obj, Sel, Obj), m->window, "makeFirstResponder:", m->view);
    m->context = GET(Obj, m->view, "openGLContext");
    if (!m->context) return false;
    ACTION(m->context, "makeCurrentContext");
    const int interval = 1;
    SEND(void, (Obj, Sel, const int *, MacInt), m->context, "setValues:forParameter:",
         &interval, (MacInt)GLSwapInterval);
    const unsigned char *(*gl_string)(unsigned) = gl_proc_mac(&m->host, "glGetString");
    const unsigned char *version = gl_string ? gl_string(0x1f02u) : NULL;
    if (!version || version[0] < '2' ||
        (version[0] == '2' && (version[1] != '.' || version[2] < '1'))) return false;

    Obj *mode = dlsym(m->appkit, "NSDefaultRunLoopMode");
    Obj *tracking = dlsym(m->appkit, "NSEventTrackingRunLoopMode");
    m->run_mode = GET(Obj, mode ? *mode : string_mac("kCFRunLoopDefaultMode"), "retain");
    m->tracking_mode = GET(Obj, tracking ? *tracking : string_mac("NSEventTrackingRunLoopMode"), "retain");
    Obj event = SEND(Obj, (Obj, Sel, MacUInt, MacPoint, MacUInt, double, MacInt, Obj, short, MacInt, MacInt),
                     CLASS("NSEvent"), "otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:",
                     (MacUInt)CocoaAppDefined, ((MacPoint){0}), 0ul, 0.0, 0L, NULL, (short)1, 0L, 0L);
    m->wake_event = GET(Obj, event, "retain");
    if (!m->wake_event || !m->run_mode || !m->tracking_mode) return false;
    Obj workspace = GET(Obj, CLASS("NSWorkspace"), "sharedWorkspace");
    m->workspace_center = GET(Obj, workspace, "notificationCenter");
    observe_mac(m, "NSWorkspaceWillSleepNotification", "pipeWillSleep:");
    observe_mac(m, "NSWorkspaceDidWakeNotification", "pipeDidWake:");
    geometry_mac(m);
    refresh_mac(m);
    return true;
}

#endif
