// Included by host_linux.c. Owns EGL/GLX context creation and presentation.
#ifdef PIPE_LINUX_MAIN

enum {
    E_NONE = 0x3038, E_RED = 0x3024, E_GREEN = 0x3023, E_BLUE = 0x3022,
    E_ALPHA = 0x3021, E_DRAWABLE = 0x3033, E_WINDOW = 4, E_RENDERABLE = 0x3040,
    E_ES2 = 4, E_OPENGL_ES = 0x30a0, E_VISUAL = 0x302e, E_VERSION = 0x3098
};

static bool create_window_linux(Linux *w, const XVisualInfo *visual)
{
    w->colormap = w->x.XCreateColormap(w->display, w->root, visual->visual, AllocNone);
    XSetWindowAttributes attrs = {
        .colormap = w->colormap, .border_pixel = 0,
        .event_mask = StructureNotifyMask | VisibilityChangeMask | ExposureMask |
                      FocusChangeMask | KeyPressMask | KeyReleaseMask | ButtonPressMask |
                      ButtonReleaseMask | PointerMotionMask | PropertyChangeMask
    };
    w->window = w->x.XCreateWindow(w->display, w->root, 0, 0, w->width, w->height, 0,
                                    visual->depth, InputOutput, visual->visual,
                                    CWColormap | CWBorderPixel | CWEventMask, &attrs);
    return w->window != None;
}

static void destroy_window_linux(Linux *w)
{
    if (w->window) w->x.XDestroyWindow(w->display, w->window);
    if (w->colormap) w->x.XFreeColormap(w->display, w->colormap);
    w->window = None;
    w->colormap = None;
}

static void close_gl_linux(Linux *w)
{
    LinuxGL *g = &w->gl;
    if (g->display) {
        g->egl_current(g->display, NULL, NULL, NULL);
        if (g->surface) g->egl_destroy_surface(g->display, g->surface);
        if (g->context) g->egl_destroy_context(g->display, g->context);
        g->egl_terminate(g->display);
    }
    if (g->glx_context) {
        g->glx_current(w->display, None, NULL);
        g->glx_destroy(w->display, g->glx_context);
    }
    // GLVND and Mesa may retain callbacks and TLS registered by the driver.
    if (g->gles_lib) dlclose(g->gles_lib);
    if (g->lib) dlclose(g->lib);
    *g = (LinuxGL){0};
}

static bool open_egl_linux(Linux *w)
{
    LinuxGL *g = &w->gl;
    g->lib = dlopen("libEGL.so.1", RTLD_LOCAL | RTLD_NOW | RTLD_NODELETE);
    if (!g->lib) return false;
    void *(*get_display)(Display *);
    int (*initialize)(void *, int *, int *);
    int (*bind_api)(unsigned);
    int (*choose)(void *, const int *, void **, int, int *);
    int (*attrib)(void *, void *, int, int *);
    void *(*context)(void *, void *, void *, const int *);
    void *(*surface)(void *, void *, Window, const int *);
    int (*interval)(void *, int);
    if (!LOAD(get_display, g->lib, "eglGetDisplay") ||
        !LOAD(initialize, g->lib, "eglInitialize") ||
        !LOAD(bind_api, g->lib, "eglBindAPI") ||
        !LOAD(choose, g->lib, "eglChooseConfig") ||
        !LOAD(attrib, g->lib, "eglGetConfigAttrib") ||
        !LOAD(context, g->lib, "eglCreateContext") ||
        !LOAD(surface, g->lib, "eglCreateWindowSurface") ||
        !LOAD(interval, g->lib, "eglSwapInterval") ||
        !LOAD(g->egl_proc, g->lib, "eglGetProcAddress") ||
        !LOAD(g->egl_current, g->lib, "eglMakeCurrent") ||
        !LOAD(g->egl_destroy_surface, g->lib, "eglDestroySurface") ||
        !LOAD(g->egl_destroy_context, g->lib, "eglDestroyContext") ||
        !LOAD(g->egl_terminate, g->lib, "eglTerminate") ||
        !LOAD(g->egl_swap, g->lib, "eglSwapBuffers")) return false;
    void *display = get_display(w->display);
    if (!display || !initialize(display, NULL, NULL)) return false;
    g->display = display;
    const int config[] = {E_DRAWABLE, E_WINDOW, E_RENDERABLE, E_ES2,
                          E_RED, 8, E_GREEN, 8, E_BLUE, 8, E_ALPHA, 0, E_NONE};
    int count, visual_id;
    if (!bind_api(E_OPENGL_ES) || !choose(display, config, &g->config, 1, &count) || !count ||
        !attrib(display, g->config, E_VISUAL, &visual_id) || !visual_id) return false;
    XVisualInfo match = {.visualid = (VisualID)visual_id, .screen = w->screen};
    XVisualInfo *visual = w->x.XGetVisualInfo(w->display, VisualIDMask | VisualScreenMask, &match, &count);
    if (!visual) return false;
    bool opened = create_window_linux(w, visual);
    w->x.XFree(visual);
    if (!opened) return false;
    const int terms[] = {E_VERSION, 2, E_NONE};
    g->context = context(display, g->config, NULL, terms);
    g->surface = surface(display, g->config, w->window, NULL);
    if (!g->context || !g->surface || !g->egl_current(display, g->surface, g->surface, g->context))
        return false;
    interval(display, 1);
    g->gles_lib = dlopen("libGLESv2.so.2", RTLD_LOCAL | RTLD_NOW | RTLD_NODELETE);
    w->host.gles = 1;
    return true;
}

static bool has_extension_linux(const char *list, const char *name)
{
    if (!list) return false;
    size_t n = strlen(name);
    for (const char *p = list; (p = strstr(p, name)); p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n])) return true;
    return false;
}

static bool open_glx_linux(Linux *w)
{
    LinuxGL *g = &w->gl;
    g->lib = dlopen("libGL.so.1", RTLD_LOCAL | RTLD_NOW | RTLD_NODELETE);
    if (!g->lib) return false;
    __typeof__(&glXChooseVisual) choose;
    __typeof__(&glXCreateContext) create;
    __typeof__(&glXQueryExtensionsString) extensions;
    if (!LOAD(choose, g->lib, "glXChooseVisual") || !LOAD(create, g->lib, "glXCreateContext") ||
        !LOAD(extensions, g->lib, "glXQueryExtensionsString") ||
        !LOAD(g->glx_current, g->lib, "glXMakeCurrent") ||
        !LOAD(g->glx_proc, g->lib, "glXGetProcAddressARB") ||
        !LOAD(g->glx_destroy, g->lib, "glXDestroyContext") ||
        !LOAD(g->glx_swap, g->lib, "glXSwapBuffers")) return false;
    int config[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8,
                    GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    XVisualInfo *visual = choose(w->display, w->screen, config);
    if (!visual) return false;
    if (create_window_linux(w, visual)) g->glx_context = create(w->display, visual, NULL, True);
    w->x.XFree(visual);
    if (!g->glx_context || !g->glx_current(w->display, w->window, g->glx_context)) return false;
    const GLubyte *(*version)(GLenum) = dlsym(g->lib, "glGetString");
    const char *v = version ? (const char *)version(GL_VERSION) : NULL;
    int major, minor;
    if (!v || sscanf(v, "%d.%d", &major, &minor) != 2 || major < 2 || (major == 2 && minor < 1))
        return false;
    const char *ext = extensions(w->display, w->screen);
    if (has_extension_linux(ext, "GLX_EXT_swap_control")) {
        PFNGLXSWAPINTERVALEXTPROC set = (PFNGLXSWAPINTERVALEXTPROC)g->glx_proc(
            (const GLubyte *)"glXSwapIntervalEXT");
        if (set) set(w->display, w->window, 1);
    } else if (has_extension_linux(ext, "GLX_MESA_swap_control")) {
        PFNGLXSWAPINTERVALMESAPROC set = (PFNGLXSWAPINTERVALMESAPROC)g->glx_proc(
            (const GLubyte *)"glXSwapIntervalMESA");
        if (set) set(1);
    } else if (has_extension_linux(ext, "GLX_SGI_swap_control")) {
        PFNGLXSWAPINTERVALSGIPROC set = (PFNGLXSWAPINTERVALSGIPROC)g->glx_proc(
            (const GLubyte *)"glXSwapIntervalSGI");
        if (set) set(1);
    }
    return true;
}

static void *gl_proc_linux(PipeHost *host, const char *name)
{
    Linux *w = host->self;
    LinuxGL *g = &w->gl;
    void *p = g->gles_lib ? dlsym(g->gles_lib, name) : NULL;
    if (!p && !w->host.gles && g->lib) p = dlsym(g->lib, name);
    if (p) return p;
    if (g->egl_proc) return (void *)g->egl_proc(name);
    return g->glx_proc ? (void *)g->glx_proc((const GLubyte *)name) : NULL;
}

static bool swap_linux(Linux *w)
{
    if (w->gl.display) return w->gl.egl_swap(w->gl.display, w->gl.surface) != 0;
    w->gl.glx_swap(w->display, w->window);
    return true;
}
#endif
