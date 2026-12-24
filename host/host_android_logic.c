// Keys, text and events of the Android host. No Android calls here, see the header.
#include "host_android_logic.h"

#include <stdlib.h>
#include <strings.h>

#ifdef __ANDROID__
#include <android/input.h>
#include <android/keycodes.h>
#else   // the few constants, so that the tests run without Android's headers; the compiler checks them below
enum { AMETA_SHIFT_ON = 1, AMETA_ALT_ON = 2, AMETA_CTRL_ON = 0x1000, AMETA_META_ON = 0x10000 };
#endif

// Android's key codes never change. Only the ones pipe uses.
enum { K_BACK = 4, K_UP = 19, K_DOWN, K_LEFT, K_RIGHT, K_CENTER, K_TAB = 61, K_SPACE = 62, K_ENTER = 66, K_DEL = 67,
       K_HEADSET = 79, K_MENU = 82, K_SEARCH = 84, K_PLAY_PAUSE = 85, K_STOP, K_NEXT, K_PREV, K_REWIND, K_FORWARD,
       K_PAGE_UP = 92, K_PAGE_DOWN, K_BUTTON_A = 96, K_BUTTON_B, K_BUTTON_X = 99, K_BUTTON_Y, K_BUTTON_L1 = 102,
       K_BUTTON_R1, K_BUTTON_L2, K_BUTTON_R2, K_BUTTON_START = 108, K_ESCAPE = 111, K_FORWARD_DEL, K_HOME = 122, K_END,
       K_PLAY = 126, K_PAUSE, K_CLOSE, K_F11 = 141, K_NUM_ENTER = 160, K_INFO = 165, K_CONTEXT = 257,
       K_NAV_PREV = 260, K_NAV_NEXT, K_NAV_IN, K_NAV_OUT, K_SKIP_FORWARD = 272, K_SKIP_BACKWARD, K_STEP_FORWARD,
       K_STEP_BACKWARD };
#ifdef __ANDROID__
_Static_assert((int)K_CENTER == AKEYCODE_DPAD_CENTER && (int)K_FORWARD == AKEYCODE_MEDIA_FAST_FORWARD &&
               (int)K_BUTTON_R2 == AKEYCODE_BUTTON_R2 && (int)K_FORWARD_DEL == AKEYCODE_FORWARD_DEL &&
               (int)K_END == AKEYCODE_MOVE_END && (int)K_CLOSE == AKEYCODE_MEDIA_CLOSE && (int)K_F11 == AKEYCODE_F11 &&
               (int)K_PAGE_DOWN == AKEYCODE_PAGE_DOWN && (int)K_BUTTON_Y == AKEYCODE_BUTTON_Y &&
               (int)K_BUTTON_START == AKEYCODE_BUTTON_START && (int)K_HEADSET == AKEYCODE_HEADSETHOOK &&
               (int)K_MENU == AKEYCODE_MENU && (int)K_SEARCH == AKEYCODE_SEARCH && (int)K_DEL == AKEYCODE_DEL &&
               (int)K_NUM_ENTER == AKEYCODE_NUMPAD_ENTER && (int)K_INFO == AKEYCODE_INFO &&
               (int)K_CONTEXT == AKEYCODE_TV_MEDIA_CONTEXT_MENU && (int)K_NAV_OUT == AKEYCODE_NAVIGATE_OUT &&
               (int)K_STEP_BACKWARD == AKEYCODE_MEDIA_STEP_BACKWARD && (int)K_PAUSE == AKEYCODE_MEDIA_PAUSE,
               "key codes");
#endif

i32 droid_key(int code, u32 base)
{
    switch (code) {
    case K_UP: return PIPE_KEY_UP;
    case K_DOWN: return PIPE_KEY_DOWN;
    case K_LEFT: case K_NAV_PREV: return PIPE_KEY_LEFT;
    case K_RIGHT: case K_NAV_NEXT: return PIPE_KEY_RIGHT;
    case K_CENTER: case K_ENTER: case K_NUM_ENTER: case K_BUTTON_A: case K_NAV_IN: return PIPE_KEY_ENTER;
    case K_BACK: case K_BUTTON_B: case K_NAV_OUT: return PIPE_KEY_BACK;
    case K_MENU: case K_BUTTON_START: case K_INFO: case K_CONTEXT: return PIPE_KEY_MENU;
    case K_ESCAPE: return PIPE_KEY_ESCAPE;
    case K_TAB: return PIPE_KEY_TAB;
    case K_SPACE: return PIPE_KEY_SPACE;
    case K_DEL: return PIPE_KEY_BACKSPACE;
    case K_FORWARD_DEL: return PIPE_KEY_DELETE;
    case K_HOME: return PIPE_KEY_HOME;
    case K_END: return PIPE_KEY_END;
    case K_PAGE_UP: return PIPE_KEY_PAGE_UP;
    case K_PAGE_DOWN: return PIPE_KEY_PAGE_DOWN;
    case K_PLAY_PAUSE: case K_HEADSET: case K_BUTTON_X: return PIPE_KEY_PLAY_PAUSE;
    case K_PLAY: return PIPE_KEY_PLAY;
    case K_PAUSE: return PIPE_KEY_PAUSE;
    case K_STOP: case K_CLOSE: return PIPE_KEY_STOP;
    case K_NEXT: case K_BUTTON_R2: return PIPE_KEY_NEXT;
    case K_PREV: case K_BUTTON_L2: return PIPE_KEY_PREV;
    case K_REWIND: case K_SKIP_BACKWARD: case K_STEP_BACKWARD: case K_BUTTON_L1: return PIPE_KEY_REWIND;
    case K_FORWARD: case K_SKIP_FORWARD: case K_STEP_FORWARD: case K_BUTTON_R1: return PIPE_KEY_FORWARD;
    case K_SEARCH: case K_BUTTON_Y: return PIPE_KEY_SEARCH;
    case K_F11: return PIPE_KEY_F11;
    default: break;
    }
    if (base <= 32 || base >= 127) return 0;
    return base >= 'A' && base <= 'Z' ? (i32)base + 32 : (i32)base;
}

u32 droid_mods(int meta, int repeat)
{
    return (meta & AMETA_SHIFT_ON ? PIPE_MOD_SHIFT : 0u) | (meta & AMETA_CTRL_ON ? PIPE_MOD_CTRL : 0u) |
           (meta & AMETA_ALT_ON ? PIPE_MOD_ALT : 0u) | (meta & AMETA_META_ON ? PIPE_MOD_META : 0u) |
           (repeat > 0 ? PIPE_MOD_REPEAT : 0u);
}

void utf16_add(Buf *out, const u16 *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        u32 c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00u);
        else if (c >= 0xD800 && c < 0xE000)
            c = 0xFFFD;
        char bytes[4];
        buf_add(out, bytes, (size_t)utf8_put(bytes, c));
    }
}

u16 *utf16_from(Str s, size_t *n)
{
    u16 *out = NEW_N(u16, s.n + 1);  // UTF-16 never needs more units than UTF-8 needs bytes
    const char *p = s.p, *end = s.p + s.n;
    size_t k = 0;
    while (p < end) {
        u32 c = utf8_next(&p, end);
        if (c >= 0x10000) {
            out[k++] = (u16)(0xD800 + ((c - 0x10000) >> 10));
            out[k++] = (u16)(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else
            out[k++] = (u16)c;
    }
    *n = k;
    return out;
}

static bool continuation(char c) { return ((u8)c & 0xC0) == 0x80; }

int ime_diff(Str old, Str now, size_t *tail)
{
    size_t same = 0, most = MIN(old.n, now.n);
    while (same < most && old.p[same] == now.p[same]) same++;
    // Two characters may share their first bytes: go back to where the differing one starts.
    while (same > 0 && ((same < old.n && continuation(old.p[same])) || (same < now.n && continuation(now.p[same]))))
        same--;
    int gone = 0;
    for (size_t i = same; i < old.n; i++) gone += !continuation(old.p[i]);
    *tail = same;
    return gone;
}

bool find_link(Str text, char *out, size_t cap)
{
    for (size_t i = 0; i + 8 < text.n; i++) {
        const char *p = text.p + i;
        size_t left = text.n - i;
        size_t scheme = !strncasecmp(p, "https://", 8) ? 8 : !strncasecmp(p, "http://", 7) ? 7 : 0;
        if (!scheme) continue;
        size_t n = scheme;
        bool open = false;
        while (n < left && (u8)p[n] > 32 && p[n] != 127 && !strchr("\"<>\\^`{|}", p[n])) open |= p[n++] == '(';
        // Punctuation at the end belongs to the sentence around the link.
        while (n > scheme && (strchr(".,;:!?'", p[n - 1]) || (p[n - 1] == ')' && !open))) n--;
        if (n == scheme) continue;
        if (n >= cap) return false;  // a shortened link would be a different one
        memcpy(out, p, n);
        out[n] = 0;
        return true;
    }
    return false;
}

float droid_scale(u32 form, float density, int w, int h)
{
    if (form == PIPE_FORM_TV && w > 0 && h > 0) return CLAMP((float)MIN(w, h) / 540.0f, 1.0f, 8.0f);
    return density >= 0.5f && density <= 8.0f ? density : 2.0f;
}

// ---- events ----
enum { MOST_EVENTS = 2048 };  // the render thread may be busy for a while; nobody presses this many keys

void events_init(EventQueue *q)
{
    *q = (EventQueue){0};
    if (pthread_mutex_init(&q->lock, NULL)) abort();
}

void events_free(EventQueue *q)
{
    events_drop(q->v, q->n);
    pthread_mutex_destroy(&q->lock);
    *q = (EventQueue){0};
}

static void add(EventQueue *q, PipeEvent e)
{
    PipeEvent *last = q->n ? &q->v[q->n - 1] : NULL;
    u32 bit = e.pointer >= 0 && e.pointer < 32 ? 1u << e.pointer : 0;
    switch (e.type) {
    case PIPE_EV_POINTER_DOWN: q->down |= bit; break;
    case PIPE_EV_POINTER_UP: case PIPE_EV_POINTER_CANCEL: q->down &= ~bit; break;
    case PIPE_EV_POINTER_MOVE:
        // Several positions between two frames: only the newest counts.
        for (int i = q->n - 1; i >= 0 && q->v[i].type == PIPE_EV_POINTER_MOVE; i--)
            if (q->v[i].pointer == e.pointer) {
                q->v[i].x = e.x, q->v[i].y = e.y;
                return;
            }
        break;
    case PIPE_EV_WHEEL:
        if (last && last->type == PIPE_EV_WHEEL) {
            last->dx += e.dx, last->dy += e.dy, last->x = e.x, last->y = e.y;
            return;
        }
        break;
    case PIPE_EV_KEY_DOWN: case PIPE_EV_KEY_UP: case PIPE_EV_SEEK: q->urgent = true; break;
    default: break;
    }
    // Full: refuse new things, but never the end of something the core has already seen begin.
    bool closes = e.type == PIPE_EV_POINTER_UP || e.type == PIPE_EV_POINTER_CANCEL || e.type == PIPE_EV_KEY_UP ||
                  e.type == PIPE_EV_SUSPEND || e.type == PIPE_EV_RESUME;
    if (q->n >= MOST_EVENTS && !closes) return;
    if (q->n == q->cap) {
        q->cap = q->cap ? q->cap * 2 : 32;
        q->v = xrealloc(q->v, mul_size((size_t)q->cap, sizeof *q->v));
    }
    if (e.text) e.text = xstrdup(e.text);
    q->v[q->n++] = e;
}

void events_push(EventQueue *q, PipeEvent e)
{
    pthread_mutex_lock(&q->lock);
    add(q, e);
    pthread_mutex_unlock(&q->lock);
}

void events_lift(EventQueue *q)
{
    pthread_mutex_lock(&q->lock);
    for (int i = 0; i < 32; i++)
        if (q->down >> i & 1) add(q, (PipeEvent){.type = PIPE_EV_POINTER_CANCEL, .pointer = i, .touch = 1});
    pthread_mutex_unlock(&q->lock);
}

int events_take(EventQueue *q, PipeEvent **out)
{
    pthread_mutex_lock(&q->lock);
    int n = q->n;
    *out = q->v;
    q->v = NULL, q->n = q->cap = 0, q->urgent = false;
    pthread_mutex_unlock(&q->lock);
    return n;
}

void events_drop(PipeEvent *v, int n)
{
    for (int i = 0; i < n; i++) free((char *)(uintptr_t)v[i].text);
    free(v);
}

bool events_urgent(EventQueue *q)
{
    pthread_mutex_lock(&q->lock);
    bool u = q->urgent;
    pthread_mutex_unlock(&q->lock);
    return u;
}
