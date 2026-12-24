// Private to host_windows.c. Translates Win32 messages and owns the pending input queue.
#ifdef PIPE_WINDOWS_MAIN

static unsigned mods_win(void)
{
    return (GetKeyState(VK_SHIFT) < 0 ? PIPE_MOD_SHIFT : 0) |
           (GetKeyState(VK_CONTROL) < 0 ? PIPE_MOD_CTRL : 0) |
           (GetKeyState(VK_MENU) < 0 ? PIPE_MOD_ALT : 0) |
           ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? PIPE_MOD_META : 0);
}

static void enqueue_win(Win *w, PipeEvent event)
{
    WinEvents *q = &w->pending;
    if (q->n == INT32_MAX) return;
    if (q->n == q->cap) {
        q->cap = q->cap ? MIN(q->cap * 2, (size_t)INT32_MAX) : 32;
        q->items = xrealloc(q->items, mul_size(q->cap, sizeof(*q->items)));
    }
    if (event.text) event.text = str_c(&q->text, str(event.text));
    q->items[q->n++] = event;
    w->dirty = true;
}

static int key_win(WPARAM vk)
{
    switch (vk) {
    case VK_RETURN: return PIPE_KEY_ENTER;
    case VK_ESCAPE: return PIPE_KEY_ESCAPE;
    case VK_BACK: return PIPE_KEY_BACKSPACE;
    case VK_TAB: return PIPE_KEY_TAB;
    case VK_DELETE: return PIPE_KEY_DELETE;
    case VK_UP: return PIPE_KEY_UP;
    case VK_DOWN: return PIPE_KEY_DOWN;
    case VK_LEFT: return PIPE_KEY_LEFT;
    case VK_RIGHT: return PIPE_KEY_RIGHT;
    case VK_HOME: return PIPE_KEY_HOME;
    case VK_END: return PIPE_KEY_END;
    case VK_PRIOR: return PIPE_KEY_PAGE_UP;
    case VK_NEXT: return PIPE_KEY_PAGE_DOWN;
    case VK_BROWSER_BACK: return PIPE_KEY_BACK;
    case VK_APPS: return PIPE_KEY_MENU;
    case VK_MEDIA_PLAY_PAUSE: return PIPE_KEY_PLAY_PAUSE;
    case VK_MEDIA_STOP: return PIPE_KEY_STOP;
    case VK_MEDIA_NEXT_TRACK: return PIPE_KEY_NEXT;
    case VK_MEDIA_PREV_TRACK: return PIPE_KEY_PREV;
    case VK_BROWSER_SEARCH: return PIPE_KEY_SEARCH;
    case VK_F11: return PIPE_KEY_F11;
    default: {
        UINT ch = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_CHAR) & 0x7fffffffu;
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        return ch >= 32 && ch < 127 ? (int)ch : 0;
    }
    }
}

static int app_key_win(LPARAM lp)
{
    switch (GET_APPCOMMAND_LPARAM(lp)) {
    case APPCOMMAND_BROWSER_BACKWARD: return PIPE_KEY_BACK;
    case APPCOMMAND_MEDIA_PLAY_PAUSE: return PIPE_KEY_PLAY_PAUSE;
    case APPCOMMAND_MEDIA_PLAY: return PIPE_KEY_PLAY;
    case APPCOMMAND_MEDIA_PAUSE: return PIPE_KEY_PAUSE;
    case APPCOMMAND_MEDIA_STOP: return PIPE_KEY_STOP;
    case APPCOMMAND_MEDIA_NEXTTRACK: return PIPE_KEY_NEXT;
    case APPCOMMAND_MEDIA_PREVIOUSTRACK: return PIPE_KEY_PREV;
    case APPCOMMAND_MEDIA_REWIND: return PIPE_KEY_REWIND;
    case APPCOMMAND_MEDIA_FAST_FORWARD: return PIPE_KEY_FORWARD;
    case APPCOMMAND_BROWSER_SEARCH: return PIPE_KEY_SEARCH;
    default: return 0;
    }
}

static void codepoint_win(Win *w, uint32_t cp, unsigned mods)
{
    if (cp < 32 || (cp >= 127 && cp < 160)) return;
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    char utf8[5] = {0};
    utf8_put(utf8, cp);
    enqueue_win(w, (PipeEvent){.type = PIPE_EV_TEXT, .mods = mods, .text = utf8});
}

static void utf16_win(Win *w, unsigned ch, unsigned mods)
{
    unsigned high = w->high_surrogate;
    w->high_surrogate = 0;
    if (ch >= 0xdc00 && ch <= 0xdfff && high) {
        codepoint_win(w, 0x10000 + ((high - 0xd800) << 10) + ch - 0xdc00, mods);
        return;
    }
    if (high) codepoint_win(w, 0xfffd, mods);
    if (ch >= 0xd800 && ch <= 0xdbff) w->high_surrogate = ch;
    else codepoint_win(w, ch, mods);
}

static void text_input_win(PipeHost *host, int on, float x, float y, float width, float height)
{
    Win *w = host->self;
    (void)width;
    if (!on) return;
    HIMC imc = ImmGetContext(w->window);
    if (imc) {
        COMPOSITIONFORM form = {.dwStyle = CFS_POINT};
        // Coordinates come from the physical-pixel client space.
        if (x >= INT32_MIN && x < 2147483648.0 && y + height >= INT32_MIN &&
            y + height < 2147483648.0) {
            form.ptCurrentPos = (POINT){(LONG)x, (LONG)(y + height)};
            ImmSetCompositionWindow(imc, &form);
        }
        ImmReleaseContext(w->window, imc);
    }
}

static void cancel_mouse_win(Win *w)
{
    if (w->mouse_buttons) {
        w->mouse_buttons = 0;
        PipeEvent e = w->mouse;
        e.type = PIPE_EV_POINTER_CANCEL;
        enqueue_win(w, e);
        if (GetCapture() == w->window) ReleaseCapture();
    }
}

static void cancel_contacts_win(Win *w)
{
    while (w->contact_count) {
        PipeEvent e = w->contacts[--w->contact_count];
        e.type = PIPE_EV_POINTER_CANCEL;
        enqueue_win(w, e);
    }
}

static void pointer_win(Win *w, UINT msg, WPARAM wp)
{
    UINT id = GET_POINTERID_WPARAM(wp);
    unsigned i = 0;
    while (i < w->contact_count && w->contacts[i].pointer != (int32_t)id) ++i;
    bool tracked = i < w->contact_count;
    POINTER_INFO info;
    if (msg == WM_POINTERCAPTURECHANGED || !w->pointer_info || !w->pointer_info(id, &info)) {
        if (tracked) {
            PipeEvent e = w->contacts[i];
            e.type = PIPE_EV_POINTER_CANCEL;
            enqueue_win(w, e);
            w->contacts[i] = w->contacts[--w->contact_count];
        }
        return;
    }
    if (info.pointerType != PT_TOUCH && info.pointerType != PT_PEN) return;
    POINT p = info.ptPixelLocation;
    if (!ScreenToClient(w->window, &p)) return;
    PipeEvent e = {.pointer = (int32_t)id, .touch = info.pointerType == PT_TOUCH,
                   .mods = mods_win(), .x = (float)p.x, .y = (float)p.y};
    if (info.pointerFlags & POINTER_FLAG_CANCELED) e.type = PIPE_EV_POINTER_CANCEL;
    else if (msg == WM_POINTERDOWN) e.type = PIPE_EV_POINTER_DOWN;
    else if (msg == WM_POINTERUP) e.type = PIPE_EV_POINTER_UP;
    else e.type = PIPE_EV_POINTER_MOVE;
    if (e.type == PIPE_EV_POINTER_UP || e.type == PIPE_EV_POINTER_CANCEL) {
        if (!tracked) return;
        w->contacts[i] = w->contacts[--w->contact_count];
    } else if (tracked) {
        w->contacts[i] = e;
    } else if (e.type == PIPE_EV_POINTER_DOWN) {
        if (w->contact_count == w->contact_cap) {
            w->contact_cap = w->contact_cap ? w->contact_cap * 2 : 8;
            w->contacts = xrealloc(w->contacts, mul_size(w->contact_cap, sizeof(*w->contacts)));
        }
        w->contacts[w->contact_count++] = e;
    } else if (e.touch) return;
    enqueue_win(w, e);
}

static void mouse_win(Win *w, UINT msg, WPARAM wp, LPARAM lp)
{
    // Win32 also promotes pen and touch messages to mouse messages.
    if (((uintptr_t)GetMessageExtraInfo() & 0xffffff00u) == 0xff515700u) return;
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    PipeEvent e = {.type = PIPE_EV_POINTER_MOVE, .mods = mods_win()};
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        if (!ScreenToClient(w->window, &p)) return;
        e.type = PIPE_EV_WHEEL;
        UINT lines = 3;
        SystemParametersInfoW(msg == WM_MOUSEWHEEL ? SPI_GETWHEELSCROLLLINES :
                              SPI_GETWHEELSCROLLCHARS, 0, &lines, 0);
        float unit = lines == WHEEL_PAGESCROLL ? (float)w->height :
                     (float)lines * 16.0f * w->scale;
        float delta = (float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * unit;
        if (msg == WM_MOUSEWHEEL) e.dy = -delta;
        else e.dx = delta;
    } else if (msg != WM_MOUSEMOVE) {
        e.button = msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ? 1 :
                   msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ? 2 : 0;
        unsigned bit = 1u << e.button;
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) {
            if (!w->mouse_buttons) SetCapture(w->window);
            w->mouse_buttons |= bit;
            e.type = PIPE_EV_POINTER_DOWN;
        } else {
            if (!(w->mouse_buttons & bit)) return;
            w->mouse_buttons &= ~bit;
            if (!w->mouse_buttons && GetCapture() == w->window) ReleaseCapture();
            e.type = PIPE_EV_POINTER_UP;
        }
    }
    e.x = (float)p.x;
    e.y = (float)p.y;
    if (e.type != PIPE_EV_WHEEL) w->mouse = e;
    enqueue_win(w, e);
}

static bool input_win(Win *w, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result)
{
    switch (msg) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP: {
        int key = key_win(wp);
        if (!key || (msg == WM_SYSKEYDOWN && wp == VK_F4)) return false;
        PipeEvent e = {.key = key, .mods = mods_win(),
                       .type = msg == WM_KEYUP || msg == WM_SYSKEYUP ?
                               PIPE_EV_KEY_UP : PIPE_EV_KEY_DOWN};
        if (e.type == PIPE_EV_KEY_DOWN && (lp & (1L << 30))) e.mods |= PIPE_MOD_REPEAT;
        enqueue_win(w, e);
        return true;
    }
    case WM_APPCOMMAND: {
        int key = app_key_win(lp);
        if (!key) return false;
        enqueue_win(w, (PipeEvent){.type = PIPE_EV_KEY_DOWN, .key = key, .mods = mods_win()});
        enqueue_win(w, (PipeEvent){.type = PIPE_EV_KEY_UP, .key = key, .mods = mods_win()});
        *result = TRUE;
        return true;
    }
    case WM_CHAR: case WM_SYSCHAR:
        utf16_win(w, (unsigned)wp, mods_win() | ((lp & (1L << 30)) ? PIPE_MOD_REPEAT : 0));
        return true;
    case WM_UNICHAR:
        if (wp != UNICODE_NOCHAR) codepoint_win(w, (uint32_t)wp, mods_win());
        *result = TRUE;
        return true;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        mouse_win(w, msg, wp, lp);
        return true;
    case WM_POINTERDOWN: case WM_POINTERUP: case WM_POINTERUPDATE: case WM_POINTERCAPTURECHANGED:
        pointer_win(w, msg, wp);
        return true;
    case WM_CAPTURECHANGED: case WM_CANCELMODE:
        cancel_mouse_win(w);
        return false;
    case WM_SETFOCUS:
        enqueue_win(w, (PipeEvent){.type = PIPE_EV_FOCUS});
        return false;
    case WM_KILLFOCUS:
        cancel_mouse_win(w);
        cancel_contacts_win(w);
        w->high_surrogate = 0;
        enqueue_win(w, (PipeEvent){.type = PIPE_EV_BLUR});
        return false;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC)
            enqueue_win(w, (PipeEvent){.type = wp == PBT_APMSUSPEND ? PIPE_EV_SUSPEND : PIPE_EV_RESUME});
        return false;
    default:
        return false;
    }
}

#endif
