// Private to host_windows.c. Native services and UTF-8 paths, owned by Win.
#ifdef PIPE_WINDOWS_MAIN

static char *win_utf8(const wchar_t *wide)
{
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0,
                                NULL, NULL);
    if (!n) return NULL;
    char *s = xalloc((size_t)n);
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, s, n, NULL, NULL)) {
        free(s);
        return NULL;
    }
    return s;
}

static wchar_t *win_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n) return NULL;
    wchar_t *wide = NEW_N(wchar_t, n);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, wide, n)) {
        free(wide);
        return NULL;
    }
    return wide;
}

static const char *win_path_join(Win *w, const char *dir, const char *name)
{
    size_t len = strlen(dir);
    const char *separator = len && dir[len - 1] == '\\' ? "" : "\\";
    return arena_fmt(&w->paths, "%s%s%s", dir, separator, name);
}

static bool paths_win(Win *w)
{
    // NT's maximum extended path length, including the terminator.
    const DWORD capacity = 32768;
    wchar_t *path = NEW_N(wchar_t, capacity);
    DWORD n = GetModuleFileNameW(NULL, path, capacity);
    if (n && n < capacity) {
        wchar_t *last = wcsrchr(path, L'\\');
        if (last) {
            if (last == path + 2 && path[1] == L':') ++last;
            *last = 0;
            w->host.exec_dir = win_utf8(path);
        }
    }
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, capacity);
    if (n && n < capacity) {
        char *local = win_utf8(path);
        if (local) {
            w->host.data_dir = arena_fmt(&w->paths, "%s\\pipe", local);
            free(local);
        }
    }
    free(path);
    if (!w->host.data_dir || !w->host.exec_dir) return false;
    wchar_t language[LOCALE_NAME_MAX_LENGTH];
    if (GetUserDefaultLocaleName(language, LOCALE_NAME_MAX_LENGTH)) {
        char *name = win_utf8(language);
        w->host.language = name ? arena_fmt(&w->paths, "%s", name) : NULL;
        free(name);
    }
    w->host.runtime_dir = win_path_join(w, w->host.exec_dir, "runtime");
    wchar_t *runtime = win_wide(w->host.runtime_dir);
    DWORD attributes = runtime ? GetFileAttributesW(runtime) : INVALID_FILE_ATTRIBUTES;
    free(runtime);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        w->host.runtime_dir = "";
    w->host.cache_dir = win_path_join(w, w->host.data_dir, "cache");
    return dir_make(w->host.cache_dir);
}

static void *gl_proc_win(PipeHost *host, const char *name)
{
    Win *w = host->self;
    PROC fn = wglGetProcAddress(name);
    uintptr_t address = (uintptr_t)fn;
    if (address <= 3 || address == UINTPTR_MAX)
        fn = GetProcAddress(w->opengl, name);
    return (void *)(uintptr_t)fn;
}

static void title_win(PipeHost *host, const char *s)
{
    Win *w = host->self;
    wchar_t *wide = win_wide(s);
    if (wide) {
        SetWindowTextW(w->window, wide);
        free(wide);
    }
}

static bool monitor_rect_win(HMONITOR monitor, RECT *rect)
{
    MONITORINFO info = {.cbSize = sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    *rect = info.rcMonitor;
    return true;
}

static void fullscreen_win(PipeHost *host, int on)
{
    Win *w = host->self;
    if (w->fullscreen == !!on) return;
    if (on) {
        RECT r;
        w->placement.length = sizeof(w->placement);
        if (!GetWindowPlacement(w->window, &w->placement) ||
            !monitor_rect_win(MonitorFromWindow(w->window, MONITOR_DEFAULTTONEAREST), &r))
            return;
        w->fullscreen = true;
        w->windowed_style = GetWindowLongPtrW(w->window, GWL_STYLE);
        SetWindowLongPtrW(w->window, GWL_STYLE, w->windowed_style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(w->window, HWND_TOP, r.left, r.top, r.right - r.left,
                     r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        w->fullscreen = false;
        SetWindowLongPtrW(w->window, GWL_STYLE, w->windowed_style);
        SetWindowPlacement(w->window, &w->placement);
        SetWindowPos(w->window, NULL, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }
}

static int is_fullscreen_win(PipeHost *host)
{
    Win *w = host->self;
    return w->fullscreen;
}

static void clipboard_set_win(PipeHost *host, const char *s)
{
    Win *w = host->self;
    wchar_t *wide = win_wide(s);
    if (!wide) return;
    size_t bytes = mul_size(wcslen(wide) + 1, sizeof(*wide));
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *p = data ? GlobalLock(data) : NULL;
    if (p) {
        memcpy(p, wide, bytes);
        GlobalUnlock(data);
        if (OpenClipboard(w->window)) {
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data))
                data = NULL; // The clipboard owns the handle after a successful transfer.
            CloseClipboard();
        }
    }
    if (data) GlobalFree(data);
    free(wide);
}

static const char *clipboard_get_win(PipeHost *host)
{
    Win *w = host->self;
    free(w->clipboard);
    w->clipboard = NULL;
    if (OpenClipboard(w->window)) {
        HGLOBAL data = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *wide = data ? GlobalLock(data) : NULL;
        if (wide) {
            size_t n = GlobalSize(data) / sizeof(*wide);
            for (size_t i = 0; i < n; ++i) {
                if (!wide[i]) {
                    w->clipboard = win_utf8(wide);
                    break;
                }
            }
            GlobalUnlock(data);
        }
        CloseClipboard();
    }
    return w->clipboard ? w->clipboard : "";
}

static void free_url_win(WinUrl *url)
{
    free(url->wide);
    free(url);
}

static void *launch_urls_win(void *arg)
{
    Win *w = arg;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        if (WaitForSingleObject(w->url_event, INFINITE) != WAIT_OBJECT_0) break;
        if (atomic_load(&w->url_stop)) break;
        WinUrl *pending = atomic_exchange(&w->urls, NULL);
        WinUrl *first = NULL;
        while (pending) {
            WinUrl *next = pending->next;
            pending->next = first;
            first = pending;
            pending = next;
        }
        while (first) {
            WinUrl *next = first->next;
            if (!atomic_load(&w->url_stop)) {
                SHELLEXECUTEINFOW info = {.cbSize = sizeof(info), .fMask = SEE_MASK_NOASYNC |
                                         SEE_MASK_FLAG_NO_UI, .lpVerb = L"open",
                                         .lpFile = first->wide, .nShow = SW_SHOWNORMAL};
                if (!ShellExecuteExW(&info)) LOGW("Could not open the URL.");
            }
            free_url_win(first);
            first = next;
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return NULL;
}

static void close_urls_win(Win *w)
{
    if (!w->url_event) return;
    atomic_store(&w->url_stop, true);
    SetEvent(w->url_event);
    thread_join(&w->url_thread);
    CloseHandle(w->url_event);
    WinUrl *url = atomic_exchange(&w->urls, NULL);
    while (url) {
        WinUrl *next = url->next;
        free_url_win(url);
        url = next;
    }
}

static void open_url_win(PipeHost *host, const char *s)
{
    Win *w = host->self;
    const char *rest = strncasecmp(s, "https://", 8) == 0 ? s + 8 :
                       strncasecmp(s, "http://", 7) == 0 ? s + 7 : NULL;
    if (!rest || !*rest || strchr("/?#", *rest) || strpbrk(s, "\r\n\t")) return;
    wchar_t *wide = win_wide(s);
    if (!wide) return;
    if (!w->url_event) {
        w->url_event = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!w->url_event || !thread_start(&w->url_thread, "pipe-open-url", launch_urls_win, w)) {
            if (w->url_event) CloseHandle(w->url_event);
            w->url_event = NULL;
            free(wide);
            LOGW("Could not start the URL launcher.");
            return;
        }
    }
    WinUrl *url = NEW(WinUrl);
    url->wide = wide;
    url->next = atomic_load(&w->urls);
    while (!atomic_compare_exchange_weak(&w->urls, &url->next, url)) {}
    SetEvent(w->url_event);
}

static void keep_awake_win(PipeHost *host, int on)
{
    (void)host;
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));
}

#endif
