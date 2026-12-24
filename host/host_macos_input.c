// Private to host_macos.c. NSResponder input and the NSTextInputClient implementation.
#ifdef PIPE_MACOS_MAIN

static void enqueue_mac(Mac *m, PipeEvent event)
{
    MacEvents *q = &m->pending;
    if (q->n == INT32_MAX) return;
    if (q->n == q->cap) {
        q->cap = q->cap ? MIN(q->cap * 2, (size_t)INT32_MAX) : 32;
        q->items = xrealloc(q->items, mul_size(q->cap, sizeof(*q->items)));
    }
    if (event.text) event.text = str_c(&q->text, str(event.text));
    q->items[q->n++] = event;
    m->dirty = true;
}

static unsigned mods_mac(Obj event)
{
    MacUInt flags = GET(MacUInt, event, "modifierFlags");
    return (flags & (1ul << 17) ? PIPE_MOD_SHIFT : 0) |
           (flags & (1ul << 18) ? PIPE_MOD_CTRL : 0) |
           (flags & (1ul << 19) ? PIPE_MOD_ALT : 0) |
           (flags & (1ul << 20) ? PIPE_MOD_META : 0);
}

static int key_code_mac(Obj event)
{
    switch (GET(unsigned short, event, "keyCode")) {
    case 0x24: case 0x4c: return PIPE_KEY_ENTER;
    case 0x35: return PIPE_KEY_ESCAPE;
    case 0x31: return PIPE_KEY_SPACE;
    case 0x33: return PIPE_KEY_BACKSPACE;
    case 0x30: return PIPE_KEY_TAB;
    case 0x75: return PIPE_KEY_DELETE;
    case 0x7e: return PIPE_KEY_UP;
    case 0x7d: return PIPE_KEY_DOWN;
    case 0x7b: return PIPE_KEY_LEFT;
    case 0x7c: return PIPE_KEY_RIGHT;
    case 0x73: return PIPE_KEY_HOME;
    case 0x77: return PIPE_KEY_END;
    case 0x74: return PIPE_KEY_PAGE_UP;
    case 0x79: return PIPE_KEY_PAGE_DOWN;
    case 0x67: return PIPE_KEY_F11;
    case 0x6e: return PIPE_KEY_MENU;
    default: {
        Obj text = GET(Obj, event, "charactersIgnoringModifiers");
        const unsigned char *s = GET(const unsigned char *, text, "UTF8String");
        if (!s || s[0] < 32 || s[0] >= 127) return 0;
        return s[0] >= 'A' && s[0] <= 'Z' ? s[0] + 'a' - 'A' : s[0];
    }
    }
}

static void key_down_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    Mac *m = active_mac;
    unsigned mods = mods_mac(event);
    if (GET(MacBool, event, "isARepeat")) mods |= PIPE_MOD_REPEAT;
    int key = key_code_mac(event);
    if (key) enqueue_mac(m, (PipeEvent){.type = PIPE_EV_KEY_DOWN, .key = key, .mods = mods});
    if (!(mods & (PIPE_MOD_CTRL | PIPE_MOD_META))) {
        Obj events = SEND(Obj, (Obj, Sel, Obj), CLASS("NSArray"), "arrayWithObject:", event);
        m->text_mods = mods;
        PUT(Obj, view, "interpretKeyEvents:", events);
        m->text_mods = 0;
    }
}

static void key_up_mac(Obj view, Sel method, Obj event)
{
    (void)view;
    (void)method;
    int key = key_code_mac(event);
    if (key) enqueue_mac(active_mac, (PipeEvent){.type = PIPE_EV_KEY_UP, .key = key,
                                                 .mods = mods_mac(event)});
}

static bool media_mac(Mac *m, Obj event)
{
    if (GET(MacUInt, event, "type") != 14 || GET(short, event, "subtype") != 8) return false;
    unsigned data = (unsigned)GET(MacInt, event, "data1");
    int key;
    switch (data >> 16) {
    case 16: key = PIPE_KEY_PLAY_PAUSE; break;
    case 17: key = PIPE_KEY_NEXT; break;
    case 18: key = PIPE_KEY_PREV; break;
    case 19: key = PIPE_KEY_FORWARD; break;
    case 20: key = PIPE_KEY_REWIND; break;
    default: return false;
    }
    unsigned state = (data >> 8) & 0xffu;
    if (state != 0x0a && state != 0x0b) return false;
    enqueue_mac(m, (PipeEvent){.type = state == 0x0a ? PIPE_EV_KEY_DOWN : PIPE_EV_KEY_UP,
                               .key = key, .mods = mods_mac(event) |
                               (data & 1u ? PIPE_MOD_REPEAT : 0)});
    return true;
}

static Obj plain_text_mac(Obj value)
{
    return SEND(MacBool, (Obj, Sel, Class), value, "isKindOfClass:",
                cocoa.get_class("NSAttributedString")) ? GET(Obj, value, "string") : value;
}

static void unmark_mac(Obj view, Sel method)
{
    (void)view;
    (void)method;
    ACTION(active_mac->marked, "release");
    active_mac->marked = NULL;
}

static void insert_mac(Obj view, Sel method, Obj value, MacRange replaced)
{
    (void)replaced;
    Mac *m = active_mac;
    const char *content = GET(const char *, plain_text_mac(value), "UTF8String");
    if (content && (unsigned char)content[0] >= 32 && (unsigned char)content[0] != 127)
        enqueue_mac(m, (PipeEvent){.type = PIPE_EV_TEXT, .mods = m->text_mods, .text = content});
    unmark_mac(view, method);
}

static void mark_mac(Obj view, Sel method, Obj value, MacRange selected, MacRange replaced)
{
    (void)replaced;
    Obj text = GET(Obj, plain_text_mac(value), "copy");
    unmark_mac(view, method);
    active_mac->marked = text;
    active_mac->selection = selected;
}

static MacBool has_mark_mac(Obj view, Sel method)
{
    (void)view;
    (void)method;
    return GET(MacUInt, active_mac->marked, "length") != 0;
}

static MacRange marked_range_mac(Obj view, Sel method)
{
    MacUInt count = GET(MacUInt, active_mac->marked, "length");
    (void)view;
    (void)method;
    return (MacRange){count ? 0ul : LONG_MAX, count};
}

static MacRange selected_range_mac(Obj view, Sel method)
{
    return has_mark_mac(view, method) ? active_mac->selection : (MacRange){LONG_MAX, 0};
}

static Obj attributes_mac(Obj view, Sel method)
{
    (void)view;
    (void)method;
    return GET(Obj, CLASS("NSArray"), "array");
}

static Obj substring_mac(Obj view, Sel method, MacRange range, MacRange *actual)
{
    (void)view;
    (void)method;
    (void)range;
    if (actual) *actual = (MacRange){LONG_MAX, 0};
    return NULL;
}

static MacUInt character_at_mac(Obj view, Sel method, MacPoint point)
{
    (void)view;
    (void)method;
    (void)point;
    return LONG_MAX;
}

static MacRect candidate_mac(Obj view, Sel method, MacRange range, MacRange *actual)
{
    (void)method;
    Mac *m = active_mac;
    if (actual) *actual = range;
    MacRect r = m->candidate, points, in_window, screen;
    RECT1(points, view, "convertRectFromBacking:", r);
#if defined(__x86_64__)
    RECT(in_window, (MacRect *, Obj, Sel, MacRect, Obj), view, "convertRect:toView:", points, NULL);
#else
    in_window = SEND(MacRect, (Obj, Sel, MacRect, Obj), view, "convertRect:toView:", points, NULL);
#endif
    RECT1(screen, m->window, "convertRectToScreen:", in_window);
    return screen;
}

static void command_mac(Obj view, Sel method, Sel command)
{
    (void)view;
    (void)method;
    (void)command;
    // The corresponding physical key has already been sent to the core.
}

static void text_input_mac(PipeHost *host, int on, float x, float y, float width, float height)
{
    Mac *m = host->self;
    if (on) {
        m->candidate = (MacRect){{x, y}, {width, height}};
        Obj context = GET(Obj, m->view, "inputContext");
        ACTION(context, "invalidateCharacterCoordinates");
    } else {
        unmark_mac(m->view, NULL);
        m->candidate = (MacRect){0};
    }
}

static void mouse_event_mac(Obj view, Obj event, unsigned type, int button)
{
    Mac *m = active_mac;
    if (button > 2) return;
    MacPoint in_window = GET(MacPoint, event, "locationInWindow");
    MacPoint in_view = SEND(MacPoint, (Obj, Sel, MacPoint, Obj), view, "convertPoint:fromView:",
                            in_window, NULL);
    MacPoint p = SEND(MacPoint, (Obj, Sel, MacPoint), view, "convertPointToBacking:", in_view);
    PipeEvent e = {.type = type, .mods = mods_mac(event), .button = button,
                   .x = (float)p.x, .y = (float)p.y};
    if (type == PIPE_EV_WHEEL) {
        bool precise = GET(MacBool, event, "hasPreciseScrollingDeltas");
        float scale = (precise ? 1.0f : 16.0f) * m->scale;
        e.dx = -(float)GET(double, event, "scrollingDeltaX") * scale;
        e.dy = -(float)GET(double, event, "scrollingDeltaY") * scale;
    } else {
        m->mouse = e;
        if (type == PIPE_EV_POINTER_DOWN) m->mouse_buttons |= 1u << button;
        if (type == PIPE_EV_POINTER_UP) {
            if (!(m->mouse_buttons & (1u << button))) return;
            m->mouse_buttons &= ~(1u << button);
        }
    }
    enqueue_mac(m, e);
}

static int button_mac(Obj event)
{
    MacInt number = GET(MacInt, event, "buttonNumber");
    if (number == 0) return 0;
    if (number == 1) return 2;
    return number == 2 ? 1 : 3;
}

static void down_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    mouse_event_mac(view, event, PIPE_EV_POINTER_DOWN, button_mac(event));
}

static void up_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    mouse_event_mac(view, event, PIPE_EV_POINTER_UP, button_mac(event));
}

static void move_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    mouse_event_mac(view, event, PIPE_EV_POINTER_MOVE, 0);
}

static void wheel_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    mouse_event_mac(view, event, PIPE_EV_WHEEL, 0);
}

static void remove_touch_mac(Mac *m, size_t i)
{
    ACTION(m->contacts[i].identity, "release");
    m->contacts[i] = m->contacts[--m->contact_count];
}

static void cancel_mac(Mac *m)
{
    if (m->mouse_buttons) {
        PipeEvent e = m->mouse;
        e.type = PIPE_EV_POINTER_CANCEL;
        enqueue_mac(m, e);
        m->mouse_buttons = 0;
    }
    while (m->contact_count) {
        size_t i = m->contact_count - 1;
        PipeEvent e = m->contacts[i].event;
        e.type = PIPE_EV_POINTER_CANCEL;
        enqueue_mac(m, e);
        remove_touch_mac(m, i);
    }
}

static void touches_mac(Obj view, Obj event, MacUInt phase, unsigned type)
{
    Mac *m = active_mac;
    Obj set = SEND(Obj, (Obj, Sel, MacUInt, Obj), event, "touchesMatchingPhase:inView:", phase, view);
    Obj iter = GET(Obj, set, "objectEnumerator");
    for (Obj touch; (touch = GET(Obj, iter, "nextObject"));) {
        if (GET(MacInt, touch, "type") != 0) continue;
        Obj identity = GET(Obj, touch, "identity");
        size_t i = 0;
        while (i < m->contact_count &&
               !SEND(MacBool, (Obj, Sel, Obj), identity, "isEqual:", m->contacts[i].identity))
            ++i;
        if (i == m->contact_count) {
            if (type != PIPE_EV_POINTER_DOWN) continue;
            if (i == m->contact_cap) {
                m->contact_cap = i ? i * 2 : 8;
                m->contacts = xrealloc(m->contacts, mul_size(m->contact_cap, sizeof(*m->contacts)));
            }
            int32_t pointer = 1;
            for (size_t j = 0; j < m->contact_count;) {
                if (m->contacts[j].event.pointer != pointer) ++j;
                else {
                    ++pointer;
                    j = 0;
                }
            }
            m->contacts[i] = (MacTouch){.identity = GET(Obj, identity, "retain"),
                                        .event.pointer = pointer};
            ++m->contact_count;
        }
        MacPoint point = SEND(MacPoint, (Obj, Sel, Obj), touch, "locationInView:", view);
        MacPoint physical = SEND(MacPoint, (Obj, Sel, MacPoint), view, "convertPointToBacking:", point);
        PipeEvent e = {.type = type, .mods = mods_mac(event),
                       .pointer = m->contacts[i].event.pointer, .touch = 1,
                       .x = (float)physical.x, .y = (float)physical.y};
        m->contacts[i].event = e;
        enqueue_mac(m, e);
        if (type == PIPE_EV_POINTER_UP || type == PIPE_EV_POINTER_CANCEL) remove_touch_mac(m, i);
    }
}

static void touch_down_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    touches_mac(view, event, 1, PIPE_EV_POINTER_DOWN);
}

static void touch_move_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    touches_mac(view, event, 2, PIPE_EV_POINTER_MOVE);
}

static void touch_up_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    touches_mac(view, event, 8, PIPE_EV_POINTER_UP);
}

static void touch_cancel_mac(Obj view, Sel method, Obj event)
{
    (void)method;
    touches_mac(view, event, 16, PIPE_EV_POINTER_CANCEL);
}

static bool view_input_mac(Class cls)
{
    Protocol *protocol = cocoa.get_protocol("NSTextInputClient");
    if (!protocol || !cocoa.add_protocol(cls, protocol)) return false;
#define METHOD(name, fn, types) cocoa.add_method(cls, cocoa.selector(name), (Imp)fn, types)
    return METHOD("keyDown:", key_down_mac, "v@:@") &&
           METHOD("keyUp:", key_up_mac, "v@:@") &&
           METHOD("mouseDown:", down_mac, "v@:@") &&
           METHOD("rightMouseDown:", down_mac, "v@:@") &&
           METHOD("otherMouseDown:", down_mac, "v@:@") &&
           METHOD("mouseUp:", up_mac, "v@:@") &&
           METHOD("rightMouseUp:", up_mac, "v@:@") &&
           METHOD("otherMouseUp:", up_mac, "v@:@") &&
           METHOD("mouseMoved:", move_mac, "v@:@") &&
           METHOD("mouseDragged:", move_mac, "v@:@") &&
           METHOD("rightMouseDragged:", move_mac, "v@:@") &&
           METHOD("otherMouseDragged:", move_mac, "v@:@") &&
           METHOD("scrollWheel:", wheel_mac, "v@:@") &&
           METHOD("touchesBeganWithEvent:", touch_down_mac, "v@:@") &&
           METHOD("touchesMovedWithEvent:", touch_move_mac, "v@:@") &&
           METHOD("touchesEndedWithEvent:", touch_up_mac, "v@:@") &&
           METHOD("touchesCancelledWithEvent:", touch_cancel_mac, "v@:@") &&
           METHOD("insertText:replacementRange:", insert_mac, "v@:@{_NSRange=QQ}") &&
           METHOD("setMarkedText:selectedRange:replacementRange:", mark_mac, "v@:@{_NSRange=QQ}{_NSRange=QQ}") &&
           METHOD("unmarkText", unmark_mac, "v@:") &&
           METHOD("hasMarkedText", has_mark_mac, MAC_BOOL_ENCODING "@:") &&
           METHOD("markedRange", marked_range_mac, "{_NSRange=QQ}@:") &&
           METHOD("selectedRange", selected_range_mac, "{_NSRange=QQ}@:") &&
           METHOD("validAttributesForMarkedText", attributes_mac, "@@:") &&
           METHOD("attributedSubstringForProposedRange:actualRange:", substring_mac, "@@:{_NSRange=QQ}^{_NSRange=QQ}") &&
           METHOD("characterIndexForPoint:", character_at_mac, "Q@:{CGPoint=dd}") &&
           METHOD("firstRectForCharacterRange:actualRange:", candidate_mac,
                  "{CGRect={CGPoint=dd}{CGSize=dd}}@:{_NSRange=QQ}^{_NSRange=QQ}") &&
           METHOD("doCommandBySelector:", command_mac, "v@::");
}
#endif
