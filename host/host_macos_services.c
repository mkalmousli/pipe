// Private to host_macos.c. Framework loading, paths and Cocoa host services.
#ifdef PIPE_MACOS_MAIN

MacObjC cocoa;

static bool load_cocoa(Mac *m)
{
    cocoa.library = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LOCAL | RTLD_NOW);
    if (!cocoa.library) return false;
#define LOAD(member, symbol) do { \
    cocoa.member = (__typeof__(cocoa.member))dlsym(cocoa.library, symbol); \
    if (!cocoa.member) return false; \
} while (0)
    LOAD(send, "objc_msgSend");
#if defined(__x86_64__)
    LOAD(send_stret, "objc_msgSend_stret");
#endif
    LOAD(selector, "sel_registerName");
    LOAD(get_class, "objc_getClass");
    LOAD(allocate_class, "objc_allocateClassPair");
    LOAD(register_class, "objc_registerClassPair");
    LOAD(add_method, "class_addMethod");
    LOAD(get_protocol, "objc_getProtocol");
    LOAD(add_protocol, "class_addProtocol");
    LOAD(pool_push, "objc_autoreleasePoolPush");
    LOAD(pool_pop, "objc_autoreleasePoolPop");
#undef LOAD
    m->appkit = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LOCAL | RTLD_NOW);
    m->gl = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LOCAL | RTLD_NOW);
    return m->appkit && m->gl;
}

static Obj string_mac(const char *text)
{
    return SEND(Obj, (Obj, Sel, const char *), CLASS("NSString"), "stringWithUTF8String:", text);
}

static bool paths_mac(Mac *m)
{
    Obj files = GET(Obj, CLASS("NSFileManager"), "defaultManager");
    Obj home_url = GET(Obj, files, "homeDirectoryForCurrentUser");
    const char *home = GET(const char *, home_url, "fileSystemRepresentation");
    if (!home || home[0] != '/') return false;
    m->host.data_dir = arena_fmt(&m->paths, "%s/Library/Application Support/pipe", home);
    m->host.cache_dir = arena_fmt(&m->paths, "%s/Library/Caches/pipe", home);
    uint32_t size = 0;
    (void)_NSGetExecutablePath(NULL, &size);
    if (!size) return false;
    char *raw = xalloc(size);
    char resolved[PATH_MAX];
    bool good = _NSGetExecutablePath(raw, &size) == 0 && realpath(raw, resolved);
    free(raw);
    if (!good) return false;
    char *end = strrchr(resolved, '/');
    if (!end) return false;
    if (end == resolved) ++end;
    *end = 0;
    m->host.exec_dir = str_c(&m->paths, str(resolved));
    m->host.runtime_dir = arena_fmt(&m->paths, "%s%sruntime", resolved,
                                    end == resolved + 1 ? "" : "/");
    struct stat runtime;
    if (stat(m->host.runtime_dir, &runtime) != 0 || !S_ISDIR(runtime.st_mode))
        m->host.runtime_dir = "";
    return dir_make(m->host.data_dir) && dir_make(m->host.cache_dir);
}

static void *gl_proc_mac(PipeHost *host, const char *name)
{
    Mac *m = host->self;
    return dlsym(m->gl, name);
}

static void title_mac(PipeHost *host, const char *text)
{
    Mac *m = host->self;
    Obj title = string_mac(text);
    if (title) PUT(Obj, m->window, "setTitle:", title);
}

static void fullscreen_mac(PipeHost *host, int on)
{
    Mac *m = host->self;
    if (m->fullscreen == !!on) return;
    if (on) {
        Obj screen = GET(Obj, m->window, "screen");
        if (!screen) screen = GET(Obj, CLASS("NSScreen"), "mainScreen");
        if (!screen) return;
        MacRect target;
        RECT0(target, screen, "frame");
        RECT0(m->placement, m->window, "frame");
        m->windowed_style = GET(MacUInt, m->window, "styleMask");
        m->fullscreen = true;
        PUT(MacUInt, m->window, "setStyleMask:", 0);
        if (GET(MacBool, m->window, "isKeyWindow")) presentation_mac(m, true);
        SEND(void, (Obj, Sel, MacRect, MacBool), m->window, "setFrame:display:",
             target, (MacBool)true);
    } else {
        m->fullscreen = false;
        presentation_mac(m, false);
        PUT(MacUInt, m->window, "setStyleMask:", m->windowed_style);
        SEND(void, (Obj, Sel, MacRect, MacBool), m->window, "setFrame:display:",
             m->placement, (MacBool)true);
    }
    PUT(Obj, m->window, "makeKeyAndOrderFront:", NULL);
    (void)SEND(MacBool, (Obj, Sel, Obj), m->window, "makeFirstResponder:", m->view);
    m->dirty = true;
}

static int is_fullscreen_mac(PipeHost *host)
{
    Mac *m = host->self;
    return m->fullscreen;
}

static void clipboard_set_mac(PipeHost *host, const char *text)
{
    (void)host;
    Obj content = string_mac(text);
    if (!content) return;
    Obj board = GET(Obj, CLASS("NSPasteboard"), "generalPasteboard");
    (void)GET(MacInt, board, "clearContents");
    (void)SEND(MacBool, (Obj, Sel, Obj, Obj), board, "setString:forType:",
               content, string_mac("public.utf8-plain-text"));
}

static const char *clipboard_get_mac(PipeHost *host)
{
    Mac *m = host->self;
    free(m->clipboard);
    Obj board = GET(Obj, CLASS("NSPasteboard"), "generalPasteboard");
    Obj content = SEND(Obj, (Obj, Sel, Obj), board, "stringForType:",
                       string_mac("public.utf8-plain-text"));
    const char *text = GET(const char *, content, "UTF8String");
    m->clipboard = text ? xstrdup(text) : NULL;
    return m->clipboard ? m->clipboard : "";
}

static void open_url_mac(PipeHost *host, const char *text)
{
    (void)host;
    const char *rest = strncasecmp(text, "https://", 8) == 0 ? text + 8 :
                       strncasecmp(text, "http://", 7) == 0 ? text + 7 : NULL;
    if (!rest || !*rest || strpbrk(text, "\r\n\t")) return;
    Obj url = SEND(Obj, (Obj, Sel, Obj), CLASS("NSURL"), "URLWithString:", string_mac(text));
    if (!url || !GET(Obj, url, "host")) return;
    Obj workspace = GET(Obj, CLASS("NSWorkspace"), "sharedWorkspace");
    Obj configuration = GET(Obj, CLASS("NSWorkspaceOpenConfiguration"), "configuration");
    typedef struct MacBlock *Completion;
    SEND(void, (Obj, Sel, Obj, Obj, Completion), workspace,
         "openURL:configuration:completionHandler:", url, configuration, NULL);
}

static void keep_awake_mac(PipeHost *host, int on)
{
    Mac *m = host->self;
    Obj process = GET(Obj, CLASS("NSProcessInfo"), "processInfo");
    if (on && !m->activity) {
        Obj token = SEND(Obj, (Obj, Sel, uint64_t, Obj), process,
                         "beginActivityWithOptions:reason:", (1ull << 40) | (1ull << 20),
                         string_mac("Playing video"));
        m->activity = GET(Obj, token, "retain");
    } else if (!on && m->activity) {
        PUT(Obj, process, "endActivity:", m->activity);
        ACTION(m->activity, "release");
        m->activity = NULL;
    }
}

#endif
