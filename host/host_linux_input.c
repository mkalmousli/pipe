// Included by host_linux.c. Translates keyboard, mouse, scroll and touch events.
#ifdef PIPE_LINUX_MAIN
static u32 modifiers_linux(unsigned state)
{
    return (state & ShiftMask ? PIPE_MOD_SHIFT : 0) |
           (state & ControlMask ? PIPE_MOD_CTRL : 0) |
           (state & Mod1Mask ? PIPE_MOD_ALT : 0) |
           (state & Mod4Mask ? PIPE_MOD_META : 0);
}

static int key_linux(KeySym key)
{
    if (key >= XK_A && key <= XK_Z) return (int)(key - XK_A + 'a');
    if (key >= XK_space && key <= XK_asciitilde) return (int)key;
    if (key >= XK_KP_0 && key <= XK_KP_9) return (int)(key - XK_KP_0 + '0');
    switch (key) {
    case XK_Return: case XK_KP_Enter: return PIPE_KEY_ENTER;
    case XK_Escape: return PIPE_KEY_ESCAPE;
    case XK_BackSpace: return PIPE_KEY_BACKSPACE;
    case XK_Tab: case XK_ISO_Left_Tab: return PIPE_KEY_TAB;
    case XK_Delete: case XK_KP_Delete: return PIPE_KEY_DELETE;
    case XK_Up: case XK_KP_Up: return PIPE_KEY_UP;
    case XK_Down: case XK_KP_Down: return PIPE_KEY_DOWN;
    case XK_Left: case XK_KP_Left: return PIPE_KEY_LEFT;
    case XK_Right: case XK_KP_Right: return PIPE_KEY_RIGHT;
    case XK_Home: case XK_KP_Home: return PIPE_KEY_HOME;
    case XK_End: case XK_KP_End: return PIPE_KEY_END;
    case XK_Page_Up: case XK_KP_Page_Up: return PIPE_KEY_PAGE_UP;
    case XK_Page_Down: case XK_KP_Page_Down: return PIPE_KEY_PAGE_DOWN;
    case XK_Menu: return PIPE_KEY_MENU;
    case XK_F11: return PIPE_KEY_F11;
    case XF86XK_Back: return PIPE_KEY_BACK;
    case XF86XK_AudioPlay: return PIPE_KEY_PLAY_PAUSE;
    case XF86XK_AudioPause: return PIPE_KEY_PAUSE;
    case XF86XK_AudioStop: return PIPE_KEY_STOP;
    case XF86XK_AudioNext: return PIPE_KEY_NEXT;
    case XF86XK_AudioPrev: return PIPE_KEY_PREV;
    case XF86XK_AudioRewind: return PIPE_KEY_REWIND;
    case XF86XK_AudioForward: case XF86XK_Forward: return PIPE_KEY_FORWARD;
    case XF86XK_Search: return PIPE_KEY_SEARCH;
    default: return 0;
    }
}

static void keyboard_linux(Linux *w, XKeyEvent *event)
{
    unsigned code = event->keycode;
    if (code >= COUNT(w->keys)) return;
    bool down = event->type == KeyPress;
    u32 mods = modifiers_linux(event->state);
    if (!down && !w->detectable && w->x.XEventsQueued(w->display, QueuedAfterReading)) {
        XEvent next;
        w->x.XPeekEvent(w->display, &next);
        if (next.type == KeyPress && next.xkey.keycode == code && next.xkey.time == event->time)
            return;
    }
    int key = w->keys[code];
    if (down) {
        if (key) mods |= PIPE_MOD_REPEAT;
        else {
            // Lookup the unshifted symbol for shortcuts, except for Num Lock.
            KeySym sym = w->x.XLookupKeysym(event, 0), actual = NoSymbol;
            char ignored[8];
            w->x.XLookupString(event, ignored, sizeof(ignored), &actual, NULL);
            key = key_linux(actual >= XK_KP_Space && actual <= XK_KP_Equal ? actual : sym);
            w->keys[code] = key;
        }
    } else {
        w->keys[code] = 0;
    }
    if (key) enqueue_linux(w, (PipeEvent){.type = down ? PIPE_EV_KEY_DOWN : PIPE_EV_KEY_UP,
                                        .key = key, .mods = mods});
    if (!down || (mods & (PIPE_MOD_CTRL | PIPE_MOD_META))) return;
    char local[128], *text = local;
    int n = 0;
    if (w->ic) {
        Status status;
        n = w->x.Xutf8LookupString(w->ic, event, text, sizeof(local) - 1, NULL, &status);
        if (status == XBufferOverflow && n > 0 && n <= 65536) {
            text = xalloc((size_t)n + 1);
            n = w->x.Xutf8LookupString(w->ic, event, text, n, NULL, &status);
        }
        if (status != XLookupChars && status != XLookupBoth) n = 0;
    } else {
        n = w->x.XLookupString(event, text, sizeof(local) - 1, NULL, NULL);
        // XLookupString returns Latin-1 when there is no UTF-8 input method.
        int bytes = n;
        char utf8[sizeof(local) * 2];
        n = 0;
        for (int i = 0; i < bytes; ++i) n += utf8_put(utf8 + n, (unsigned char)local[i]);
        if (n >= (int)sizeof(local)) text = xalloc((size_t)n + 1);
        memcpy(text, utf8, (size_t)n);
    }
    if (n > 0 && (unsigned char)text[0] >= 32 && (unsigned char)text[0] != 127) {
        text[n] = 0;
        enqueue_linux(w, (PipeEvent){.type = PIPE_EV_TEXT, .mods = mods, .text = text});
    }
    if (text != local) free(text);
}

static void cancel_input_linux(Linux *w)
{
    for (int i = 0; i < COUNT(w->contacts); ++i) {
        LinuxTouch *touch = &w->contacts[i];
        if (!touch->event.pointer) continue;
        touch->event.type = PIPE_EV_POINTER_CANCEL;
        enqueue_linux(w, touch->event);
        *touch = (LinuxTouch){0};
    }
    if (w->buttons) {
        w->mouse.type = PIPE_EV_POINTER_CANCEL;
        enqueue_linux(w, w->mouse);
        w->buttons = 0;
    }
    for (int i = 0; i < COUNT(w->keys); ++i) {
        if (w->keys[i]) enqueue_linux(w, (PipeEvent){.type = PIPE_EV_KEY_UP, .key = w->keys[i]});
        w->keys[i] = 0;
    }
}

static void mouse_linux(Linux *w, u32 type, unsigned detail, float x, float y, u32 mods)
{
    PipeEvent event = {.type = type, .x = x, .y = y, .mods = mods};
    if (type != PIPE_EV_POINTER_MOVE) {
        if (detail >= 4 && detail <= 7) {
            if (type != PIPE_EV_POINTER_DOWN) return;
            float step = 48 * w->scale;
            event.type = PIPE_EV_WHEEL;
            if (detail <= 5) event.dy = detail == 4 ? -step : step;
            else event.dx = detail == 6 ? -step : step;
            enqueue_linux(w, event);
            return;
        }
        if (detail < 1 || detail > 3) return;
        event.button = (int)detail - 1;
        unsigned bit = 1u << event.button;
        if (type == PIPE_EV_POINTER_DOWN) {
            if (w->buttons & bit) return;
            w->buttons |= bit;
        } else {
            if (!(w->buttons & bit)) return;
            w->buttons &= ~bit;
        }
    }
    w->mouse = event;
    enqueue_linux(w, event);
}

static void touch_linux(Linux *w, const XIDeviceEvent *event)
{
    int slot = -1, available = -1;
    for (int i = 0; i < COUNT(w->contacts); ++i) {
        const LinuxTouch *touch = &w->contacts[i];
        if (!touch->event.pointer && available < 0) available = i;
        if (touch->event.pointer && touch->id == event->detail && touch->source == event->sourceid)
            slot = i;
    }
    if (event->evtype == XI_TouchBegin) {
        if (slot >= 0 || available < 0) return;
        slot = available;
    } else if (slot < 0) return;
    u32 type = PIPE_EV_POINTER_MOVE;
    if (event->evtype == XI_TouchBegin) type = PIPE_EV_POINTER_DOWN;
    if (event->evtype == XI_TouchEnd) type = PIPE_EV_POINTER_UP;
    PipeEvent out = {.type = type, .pointer = slot + 1, .touch = 1,
                     .x = (float)event->event_x, .y = (float)event->event_y,
                     .mods = modifiers_linux((unsigned)event->mods.effective)};
    enqueue_linux(w, out);
    if (type == PIPE_EV_POINTER_UP) w->contacts[slot] = (LinuxTouch){0};
    else w->contacts[slot] = (LinuxTouch){event->detail, event->sourceid, out};
}

static void scroll_classes_linux(Linux *w, XIAnyClassInfo **classes, int count)
{
    for (int i = 0; i < count; ++i) {
        if (classes[i]->type != XIScrollClass) continue;
        XIScrollClassInfo *info = (XIScrollClassInfo *)classes[i];
        if (!isfinite(info->increment) || info->increment == 0) continue;
        size_t index = 0;
        for (; index < w->n_scroll; ++index)
            if (w->scroll[index].source == info->sourceid &&
                w->scroll[index].type == info->scroll_type) break;
        if (index == w->n_scroll) {
            w->scroll = xrealloc(w->scroll, mul_size(index + 1, sizeof(*w->scroll)));
            ++w->n_scroll;
        } else if (!(info->flags & XIScrollFlagPreferred)) continue;
        LinuxScroll axis = {.source = info->sourceid, .axis = info->number,
                            .type = info->scroll_type, .increment = info->increment};
        for (int j = 0; j < count; ++j) {
            if (classes[j]->type != XIValuatorClass) continue;
            XIValuatorClassInfo *valuator = (XIValuatorClassInfo *)classes[j];
            if (valuator->sourceid == axis.source && valuator->number == axis.axis) {
                axis.last = valuator->value;
                axis.seen = isfinite(axis.last);
                break;
            }
        }
        w->scroll[index] = axis;
    }
}

static void query_scroll_linux(Linux *w)
{
    __typeof__(&XIQueryDevice) query;
    __typeof__(&XIFreeDeviceInfo) release;
    if (!LOAD(query, w->xi, "XIQueryDevice") || !LOAD(release, w->xi, "XIFreeDeviceInfo")) return;
    int count = 0;
    XIDeviceInfo *devices = query(w->display, XIAllDevices, &count);
    w->n_scroll = 0;
    if (!devices) return;
    for (int i = 0; i < count; ++i)
        if (devices[i].enabled && devices[i].use != XIMasterPointer)
            scroll_classes_linux(w, devices[i].classes, devices[i].num_classes);
    release(devices);
}

static void scroll_linux(Linux *w, const XIDeviceEvent *event)
{
    PipeEvent wheel = {.type = PIPE_EV_WHEEL, .x = (float)event->event_x,
                       .y = (float)event->event_y, .mods = modifiers_linux((unsigned)event->mods.effective)};
    const double *value = event->valuators.values;
    for (int axis = 0; axis < event->valuators.mask_len * 8; ++axis) {
        if (!XIMaskIsSet(event->valuators.mask, axis)) continue;
        double current = *value++;
        if (!isfinite(current)) continue;
        for (size_t i = 0; i < w->n_scroll; ++i) {
            LinuxScroll *scroll = &w->scroll[i];
            if (scroll->source != event->sourceid || scroll->axis != axis) continue;
            double delta = scroll->seen ? (current - scroll->last) / scroll->increment : 0;
            scroll->last = current;
            scroll->seen = true;
            float pixels = (float)CLAMP(delta, -1000.0, 1000.0) * 48 * w->scale;
            if (scroll->type == XIScrollTypeVertical) wheel.dy = pixels;
            else wheel.dx = pixels;
        }
    }
    if (wheel.dx || wheel.dy) enqueue_linux(w, wheel);
}

static bool emulated_wheel_linux(const Linux *w, const XIDeviceEvent *event)
{
    if (!(event->flags & XIPointerEmulated) || event->detail < 4 || event->detail > 7)
        return false;
    int orientation = event->detail <= 5 ? XIScrollTypeVertical : XIScrollTypeHorizontal;
    for (size_t i = 0; i < w->n_scroll; ++i)
        if (w->scroll[i].source == event->sourceid && w->scroll[i].type == orientation)
            return true;
    return false;
}

static void xi_event_linux(Linux *w, XGenericEventCookie *cookie)
{
    if (!w->xi_pointer || cookie->extension != w->xi_opcode ||
        !w->x.XGetEventData(w->display, cookie)) return;
    const XIDeviceEvent *e = cookie->data;
    switch (cookie->evtype) {
    case XI_TouchBegin: case XI_TouchUpdate: case XI_TouchEnd:
        touch_linux(w, e);
        break;
    case XI_ButtonPress: case XI_ButtonRelease:
        if (!(e->flags & XITouchEmulatingPointer) && !emulated_wheel_linux(w, e))
            mouse_linux(w, e->evtype == XI_ButtonPress ? PIPE_EV_POINTER_DOWN : PIPE_EV_POINTER_UP,
                        (unsigned)e->detail, (float)e->event_x, (float)e->event_y,
                        modifiers_linux((unsigned)e->mods.effective));
        break;
    case XI_Motion:
        if (!(e->flags & XITouchEmulatingPointer)) {
            scroll_linux(w, e);
            if (w->mouse.x != (float)e->event_x || w->mouse.y != (float)e->event_y)
                mouse_linux(w, PIPE_EV_POINTER_MOVE, 0, (float)e->event_x, (float)e->event_y,
                            modifiers_linux((unsigned)e->mods.effective));
        }
        break;
    case XI_HierarchyChanged:
        cancel_input_linux(w);
        query_scroll_linux(w);
        break;
    default:
        break;
    }
    w->x.XFreeEventData(w->display, cookie);
}

static void open_xi_linux(Linux *w)
{
    w->xi = dlopen("libXi.so.6", RTLD_LOCAL | RTLD_NOW);
    if (!w->xi) return;
    __typeof__(&XIQueryVersion) version;
    __typeof__(&XISelectEvents) select;
    int unused, major = 2, minor = 2;
    if (!LOAD(version, w->xi, "XIQueryVersion") || !LOAD(select, w->xi, "XISelectEvents") ||
        !w->x.XQueryExtension(w->display, "XInputExtension", &w->xi_opcode, &unused, &unused) ||
        version(w->display, &major, &minor) != Success || major < 2) return;
    unsigned char mask[XIMaskLen(XI_TouchEnd)] = {0};
    XISetMask(mask, XI_ButtonPress);
    XISetMask(mask, XI_ButtonRelease);
    XISetMask(mask, XI_Motion);
    if (major > 2 || minor >= 2) {
        XISetMask(mask, XI_TouchBegin);
        XISetMask(mask, XI_TouchUpdate);
        XISetMask(mask, XI_TouchEnd);
    }
    XIEventMask window = {.deviceid = XIAllMasterDevices, .mask_len = sizeof(mask), .mask = mask};
    unsigned char hierarchy[XIMaskLen(XI_HierarchyChanged)] = {0};
    XISetMask(hierarchy, XI_HierarchyChanged);
    XIEventMask root = {.deviceid = XIAllDevices, .mask_len = sizeof(hierarchy), .mask = hierarchy};
    unsigned long request = NextRequest(w->display);
    w->xi_pointer = select(w->display, w->window, &window, 1) == Success;
    if (w->xi_pointer) select(w->display, w->root, &root, 1);
    w->x.XSync(w->display, False);
    if (x_error_serial == request) w->xi_pointer = false;
    if (w->xi_pointer && (major > 2 || minor >= 1)) query_scroll_linux(w);
}
#endif
