// Win32 window, WGL context and main loop. Win owns the context and pending events.
#if defined(_WIN32)
#define PIPE_WINDOWS_MAIN
#define UNICODE 1
#define _UNICODE 1
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <GL/gl.h>
#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <stdlib.h>
#include <stdio.h>
#include <strings.h>
#include <wchar.h>

#include "host_core.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#ifndef PIPE_HOST_BUILD
#define PIPE_HOST_BUILD 1u
#endif

typedef struct {
    PipeEvent *items;
    size_t n, cap;
    Arena text;
} WinEvents;

typedef struct WinUrl {
    struct WinUrl *next;
    wchar_t *wide;
} WinUrl;

typedef struct {
    PipeHost host;
    HostCore *core;
    HWND window;
    HDC dc;
    HGLRC context;
    HMODULE opengl;
    HANDLE wake_event;
    HANDLE deadline_timer, url_event;
    Thread url_thread;
    _Atomic(WinUrl *) urls;
    atomic_bool url_stop;
    Arena paths;
    WinEvents pending, frame_events;
    char *clipboard;
    WINDOWPLACEMENT placement;
    LONG_PTR windowed_style;
    HMONITOR monitor;
    PipeEvent mouse, *contacts;
    unsigned mouse_buttons, contact_count, contact_cap, high_surrogate;
    BOOL (WINAPI *pointer_info)(UINT32, POINTER_INFO *);
    u64 deadline, refresh;
    int width, height;
    float scale;
    bool fullscreen, minimized, suspended, dirty, in_frame, sizing, quit, vsync;
} Win;

#include "host_windows_input.c"
#include "host_windows_services.c"

static void wake_win(PipeHost *host)
{
    Win *w = host->self;
    SetEvent(w->wake_event);
}

static void quit_win(PipeHost *host)
{
    Win *w = host->self;
    w->quit = true;
}

static void refresh_win(Win *w)
{
    w->monitor = MonitorFromWindow(w->window, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi = {.cbSize = sizeof(mi)};
    DEVMODEW mode = {.dmSize = sizeof(mode)};
    unsigned rate = 60;
    if (GetMonitorInfoW(w->monitor, (MONITORINFO *)&mi) &&
        EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
        mode.dmDisplayFrequency > 1)
        rate = mode.dmDisplayFrequency;
    w->refresh = 1000000000ull / rate;
    if (w->core) hostcore_set_refresh(w->core, w->refresh);
}

static void render_win(Win *w)
{
    if (!w->core || w->in_frame || w->quit) return;
    if (WaitForSingleObject(w->wake_event, 0) == WAIT_OBJECT_0) w->dirty = true;
    bool hidden = w->minimized || !IsWindowVisible(w->window);
    if ((hidden && w->suspended) || w->width <= 0 || w->height <= 0) return;
    u64 start = now_ns();
    if (hidden != w->suspended) {
        if (hidden) {
            cancel_mouse_win(w);
            cancel_contacts_win(w);
        }
        w->suspended = hidden;
        enqueue_win(w, (PipeEvent){.type = hidden ? PIPE_EV_SUSPEND : PIPE_EV_RESUME});
    }
    if (!w->dirty && start < w->deadline) return;

    w->dirty = false;
    w->in_frame = true;
    WinEvents spare = w->frame_events;
    w->frame_events = w->pending;
    w->pending = spare;
    PipeFrame frame = {.size = sizeof(frame), .width = w->width, .height = w->height,
                       .scale = w->scale, .form = PIPE_FORM_DESKTOP, .now_ns = start,
                       .events = w->frame_events.items, .n_events = (int32_t)w->frame_events.n};
    u64 delay = hostcore_frame(w->core, &frame);
    if (!hidden && !w->minimized && !w->quit) SwapBuffers(w->dc);
    w->frame_events.n = 0;
    arena_reset(&w->frame_events.text);
    if (!delay && !w->vsync) delay = w->refresh;
    w->deadline = delay > UINT64_MAX - start ? UINT64_MAX : start + delay;
    w->in_frame = false;
}

static LRESULT CALLBACK window_win(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Win *w = (Win *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        w = ((const CREATESTRUCTW *)lp)->lpCreateParams;
        w->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    }
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);
    LRESULT result = 0;
    if (input_win(w, msg, wp, lp, &result)) return result;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        w->dirty = true;
        if (w->sizing) render_win(w);
        return 0;
    }
    case WM_SHOWWINDOW:
        w->dirty = true;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE: {
        w->minimized = wp == SIZE_MINIMIZED;
        if (!w->minimized) {
            RECT rect;
            if (GetClientRect(hwnd, &rect) && rect.right > rect.left && rect.bottom > rect.top) {
                w->width = rect.right - rect.left;
                w->height = rect.bottom - rect.top;
            }
        }
        w->dirty = true;
        if (w->sizing) render_win(w);
        return 0;
    }
    case WM_DPICHANGED: {
        w->scale = (float)HIWORD(wp) / 96.0f;
        RECT rect = *(const RECT *)lp;
        if (w->fullscreen)
            monitor_rect_win(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &rect);
        SetWindowPos(hwnd, NULL, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        w->dirty = true;
        return 0;
    }
    case WM_DISPLAYCHANGE: {
        refresh_win(w);
        RECT rect;
        if (w->fullscreen && monitor_rect_win(w->monitor, &rect))
            SetWindowPos(hwnd, NULL, rect.left, rect.top, rect.right - rect.left,
                         rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        w->dirty = true;
        break;
    }
    case WM_MOVE:
        if (!IsIconic(hwnd) &&
            MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != w->monitor)
            refresh_win(w);
        break;
    case WM_ENTERSIZEMOVE:
        w->sizing = true;
        SetTimer(hwnd, 1, USER_TIMER_MINIMUM, NULL);
        break;
    case WM_EXITSIZEMOVE:
        w->sizing = false;
        KillTimer(hwnd, 1);
        w->dirty = true;
        break;
    case WM_TIMER:
        if (wp == 1 && w->sizing) render_win(w);
        return 0;
    case WM_CLOSE:
        w->quit = true;
        if (w->sizing) PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void dpi_win(HMODULE user)
{
    BOOL (WINAPI *context)(DPI_AWARENESS_CONTEXT) =
        (__typeof__(context))(uintptr_t)GetProcAddress(user, "SetProcessDpiAwarenessContext");
    if (!context || !context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
}

static bool window_open_win(Win *w, HINSTANCE instance)
{
    HMODULE user = GetModuleHandleW(L"user32.dll");
    dpi_win(user);
    w->pointer_info = (__typeof__(w->pointer_info))(uintptr_t)GetProcAddress(user, "GetPointerInfo");
    WNDCLASSEXW cls = {.cbSize = sizeof(cls), .style = CS_OWNDC,
                       .lpfnWndProc = window_win, .hInstance = instance,
                       .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"PipeWindow"};
    if (!RegisterClassExW(&cls)) return false;
    UINT (WINAPI *system_dpi)(void) =
        (__typeof__(system_dpi))(uintptr_t)GetProcAddress(user, "GetDpiForSystem");
    UINT dpi = system_dpi ? system_dpi() : 96;
    w->scale = (float)dpi / 96.0f;
    const DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rect = {0, 0, MulDiv(1000, dpi, 96), MulDiv(640, dpi, 96)};
    BOOL (WINAPI *adjust)(LPRECT, DWORD, BOOL, DWORD, UINT) =
        (__typeof__(adjust))(uintptr_t)GetProcAddress(user, "AdjustWindowRectExForDpi");
    if (adjust) adjust(&rect, style, FALSE, 0, dpi);
    else AdjustWindowRectEx(&rect, style, FALSE, 0);
    w->window = CreateWindowExW(0, cls.lpszClassName, L"pipe", style, CW_USEDEFAULT,
                                CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                NULL, NULL, instance, w);
    if (!w->window) return false;
    UINT (WINAPI *window_dpi)(HWND) =
        (__typeof__(window_dpi))(uintptr_t)GetProcAddress(user, "GetDpiForWindow");
    UINT actual_dpi = window_dpi ? window_dpi(w->window) : dpi;
    if (actual_dpi) w->scale = (float)actual_dpi / 96.0f;
    refresh_win(w);
    return true;
}

static bool gl_open_win(Win *w)
{
    w->opengl = GetModuleHandleW(L"opengl32.dll");
    w->dc = GetDC(w->window);
    if (!w->opengl || !w->dc) return false;
    PIXELFORMATDESCRIPTOR pixel = {.nSize = sizeof(pixel), .nVersion = 1,
                                   .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL |
                                              PFD_DOUBLEBUFFER,
                                   .iPixelType = PFD_TYPE_RGBA, .cColorBits = 24,
                                   .cAlphaBits = 8, .iLayerType = PFD_MAIN_PLANE};
    int format = ChoosePixelFormat(w->dc, &pixel);
    if (!format || !SetPixelFormat(w->dc, format, &pixel)) return false;
    w->context = wglCreateContext(w->dc);
    if (!w->context || !wglMakeCurrent(w->dc, w->context)) return false;
    const char *version = (const char *)glGetString(GL_VERSION);
    if (!version || version[0] < '2' ||
        (version[0] == '2' && (version[1] != '.' || version[2] < '1')))
        return false;
    BOOL (WINAPI *interval)(int) = (__typeof__(interval))gl_proc_win(&w->host, "wglSwapIntervalEXT");
    w->vsync = interval && interval(1);
    return true;
}

static void loop_win(Win *w)
{
    while (!w->quit) {
        MSG msg;
        // Bound each batch so a full input queue cannot starve the renderer.
        for (unsigned i = 0; i < 128 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == WM_QUIT) {
                w->quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (w->quit) break;
        }
        render_win(w);
        if (w->quit) break;
        if (!w->suspended && w->dirty) continue;
        DWORD timeout = INFINITE;
        HANDLE handles[] = {w->wake_event, w->deadline_timer};
        DWORD count = 1;
        if (!w->suspended && w->deadline != UINT64_MAX) {
            u64 now = now_ns();
            if (w->deadline <= now) continue;
            u64 remaining = w->deadline - now;
            if (w->deadline_timer) {
                LARGE_INTEGER due = {.QuadPart = -(LONGLONG)(1 + (remaining - 1) / 100)};
                if (SetWaitableTimer(w->deadline_timer, &due, 0, NULL, NULL, FALSE))
                    count = 2;
            }
            if (count == 1) timeout = (DWORD)MIN(1 + (remaining - 1) / 1000000, INFINITE - 1ull);
        }
        DWORD reason = MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT,
                                                   MWMO_INPUTAVAILABLE);
        if (reason == WAIT_OBJECT_0) w->dirty = true;
        if (reason == WAIT_FAILED) {
            fputs("pipe: message wait failed\n", stderr);
            w->quit = true;
        }
    }
}

static void close_win(Win *w)
{
    if (w->core) {
        w->in_frame = true;
        hostcore_shutdown(w->core);
        w->core = NULL;
    }
    close_urls_win(w);
    keep_awake_win(&w->host, 0);
    if (w->context) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(w->context);
    }
    if (w->dc) ReleaseDC(w->window, w->dc);
    if (w->window) DestroyWindow(w->window);
    if (w->deadline_timer) CloseHandle(w->deadline_timer);
    if (w->wake_event) CloseHandle(w->wake_event);
    free(w->clipboard);
    free(w->contacts);
    free(w->pending.items);
    free(w->frame_events.items);
    arena_free(&w->pending.text);
    arena_free(&w->frame_events.text);
    free((void *)w->host.exec_dir);
    arena_free(&w->paths);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)command;
    Win w = {.scale = 1, .deadline = UINT64_MAX, .dirty = true};
    w.host = (PipeHost){.self = &w, .platform = "windows-x86_64", .host_build = PIPE_HOST_BUILD,
                        .wake = wake_win, .gl_proc = gl_proc_win, .set_title = title_win,
                        .set_fullscreen = fullscreen_win, .is_fullscreen = is_fullscreen_win,
                        .text_input = text_input_win, .set_clipboard = clipboard_set_win,
                        .get_clipboard = clipboard_get_win, .open_url = open_url_win,
                        .keep_awake = keep_awake_win, .quit = quit_win};
    atomic_init(&w.urls, NULL);
    atomic_init(&w.url_stop, false);
    w.wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    w.deadline_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                               TIMER_ALL_ACCESS);
    char err[512] = "Could not initialize the application directories, window or OpenGL 2.1.";
    if (w.wake_event && paths_win(&w) && window_open_win(&w, instance) && gl_open_win(&w)) {
        const char *bundled = win_path_join(&w, w.host.exec_dir, PIPE_CORE_FILE);
        HostCoreOptions options = {.bundled_core = bundled, .frame_ns = w.refresh};
        w.core = hostcore_init(&w.host, &options, err, sizeof(err));
    }
    int status = w.core ? 0 : 1;
    if (w.core) {
        int argc = 0;
        wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv && argc > 1 && argv[1][0]) {
            char *url = win_utf8(argv[1]);
            if (url) {
                enqueue_win(&w, (PipeEvent){.type = PIPE_EV_OPEN_URL, .text = url});
                free(url);
            }
        }
        if (argv) LocalFree(argv);
        ShowWindow(w.window, show);
        loop_win(&w);
    } else {
        OutputDebugStringA(err);
        wchar_t *message = win_wide(err);
        MessageBoxW(w.window, message ? message : L"Could not start pipe.", L"pipe",
                    MB_ICONERROR | MB_OK);
        free(message);
    }
    close_win(&w);
    return status;
}
#endif
