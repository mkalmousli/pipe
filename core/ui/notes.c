// What is going on, as pictures: how far a video is with loading, which sources have answered, short notices, how
// often something was seen and liked. Words are left only where a picture would leave a doubt.
#include <math.h>

#include "ui.h"

// ---- a video that is not there yet ----
static void stages(Ui *ui, float cx, float cy, int now)
{
    static const Icon icons[] = {IC_SEARCH, IC_LINK, IC_PLAY};   // found, opened, playing
    float gap = UX(46), x = cx - gap, pulse = 0.5f + 0.5f * cosf((float)(ui->now / 1000000 % 1200) / 1200 * 6.2831853f);
    float w = 2 * gap + UX(40), h = UX(30);
    gfx_rect(ui->g, (Rect){cx - w / 2, cy - h / 2, w, h}, h / 2, 0x0a0c0da0);
    for (int i = 0; i < COUNT(icons); i++, x += gap) {
        if (i) {
            float full = gap - UX(26), done = anim(ui, id_at(ID("stage-line"), (u64)i), i <= now ? 1 : 0, 260);
            Rect r = {x - gap + UX(13), cy - UX(1), full, UX(2)};
            gfx_rect(ui->g, r, UX(1), 0xffffff38);
            r.w *= done;
            gfx_rect(ui->g, r, UX(1), ui->t->accent);
        }
        Color c = i < now ? ui->t->accent : i > now ? 0xffffff60 : mix_color(ui->t->accent, 0xffffffff, pulse);
        draw_icon(ui, icons[i], x, cy, UX(18), c);
    }
}

void loading_note(Ui *ui, Rect r)
{
    const Watch *w = &ui->w;
    bool waits = !w->error && (!w->player.ops || w->ps.status == PIPE_PLAYER_OPENING || w->ps.status == PIPE_PLAYER_BUFFERING);
    float v = anim(ui, ID("loading"), waits ? 1 : 0, 400);
    if (v < 0.5f)   // short waits are not worth a sign
        return;
    bool first = !w->begun && w->opened_at;
    float part = 0;
    if (first) {
        float gone = (float)((ui->now - w->opened_at) / 1000000), all = (float)MAX(ui->store.set.load_ms, 1);
        part = gone < all ? 0.9f * gone / all : 1 - 0.1f * all / gone;   // slows down instead of lying
    } else if (w->player.ops) {
        part = fminf(1, (float)MAX(w->ps.buffered_us - w->ps.position_us, 0) / 3e6f);
    }
    part = waits ? anim(ui, ID("loading-part"), fmaxf(part, 0.02f), 160) : 1;
    float a = (v - 0.5f) * 2, cx = r.x + r.w / 2, cy = r.y + r.h / 2, big = UX(CLAMP(r.h / ui->u * 0.1f, 42.f, 56.f));
    float grow = waits ? 0.9f + 0.1f * a : 1.12f - 0.12f * a, rad = big * grow;   // leaves by opening up
    bool covered = touch_ui(ui) && controls_up(ui);   // the button is in the middle of the ring already
    float bare = anim(ui, ID("loading-bare"), covered ? 0 : 1, 160);
    set_alpha(ui, a);
    gfx_rect(ui->g, (Rect){cx - rad - UX(8), cy - rad - UX(8), 2 * rad + UX(16), 2 * rad + UX(16)}, rad + UX(8), 0x0a0c0d90);
    ring(ui, cx, cy, rad, UX(4.5f), part, 0xffffff28, ui->t->accent);
    if (waits)
        ring_busy(ui, cx, cy, rad - UX(8.5f), UX(2), 0xffffff90);
    if (bare > 0) {
        set_alpha(ui, a * bare);
        if (first) {
            int stage = !w->player.ops ? 0 : w->ps.status == PIPE_PLAYER_OPENING ? 1 : 2;
            draw_mark(ui, cx - rad * 0.36f, cy - rad * 0.36f, rad * 0.72f);
            if (r.h > UX(170))
                stages(ui, cx, cy + rad + UX(30), stage);
        } else {
            draw_icon(ui, IC_PLAY, cx, cy, rad * 0.8f, 0xffffffe0);
        }
    }
    set_alpha(ui, 1);
}

// Each source of the home page is one piece of a line; the ones still asked glow in turn.
float sources_note(Ui *ui, float x, float y, float w)
{
    const Feed *f = &ui->feed;
    int here = 0;
    for (int i = 0; i < f->n; i++)
        here += !f->src[i].ticket;
    bool on = f->n && here < f->n;
    float v = anim(ui, ID("sources"), on ? 1 : 0, 300);
    if (v <= 0 || !f->n)
        return 0;
    float gap = UX(4), h = UX(4), pw = (w - gap * (float)(f->n - 1)) / (float)f->n;
    set_alpha(ui, v);
    for (int i = 0; i < f->n; i++) {
        float full = anim(ui, id_at(ID("source"), (u64)i), i < here ? 1 : 0, 320), t = (float)(ui->now / 1000000 % 1400) / 1400;
        float glow = powf(0.5f + 0.5f * cosf(6.2831853f * (t - (float)i / (float)f->n)), 3);
        Rect r = {x + (float)i * (pw + gap), y, pw, h};
        gfx_rect(ui->g, r, h / 2, mix_color(ui->t->raised, ui->t->text3, glow * 0.7f));
        r.w *= full;
        if (full > 0)
            gfx_rect(ui->g, r, h / 2, ui->t->accent);
    }
    set_alpha(ui, 1);
    if (on)
        ui_need(ui, 32000000);
    return UX(20) * v;
}

// ---- short notices ----
typedef struct Sign { Icon icon; Str text; float level; } Sign;   // level: a bar instead of the text, -1 none

// What a notice is about follows from its words, so it needs no state and is the same after a change of the core.
static Sign sign_of(Ui *ui)
{
    static const struct { TextId text; Icon icon; } signs[] = {
        {T_NOW_SAVED, IC_SAVED}, {T_NOW_UNSAVED, IC_SAVE}, {T_NOW_SUBSCRIBED, IC_CHECK}, {T_NOW_UNSUBSCRIBED, IC_USER},
        {T_COPIED, IC_LINK}, {T_QUEUED, IC_QUEUE}, {T_SHUFFLED, IC_SHUFFLE}, {T_REPEAT_OFF, IC_REPEAT}, {T_REPEAT_ALL, IC_REPEAT},
        {T_REPEAT_ONE, IC_REPEAT_ONE}, {T_SOUND_ON, IC_SOUND}, {T_SOUND_OFF, IC_SOUND}, {T_CLEARED, IC_TRASH}, {T_SLEPT, IC_CLOCK},
        {T_NO_CAPTIONS, IC_CAPTIONS}, {T_CAPTIONS_FAILED, IC_CAPTIONS}, {T_NOW_HIDDEN, IC_CHECK}};
    Str s = str(ui->toast), skip = T(T_SKIPPED), volume = T(T_VOLUME), speed = T(T_SPEED);
    for (int i = 0; i < COUNT(signs); i++)
        if (str_eq(s, T(signs[i].text)))
            return (Sign){signs[i].icon, s, -1};
    if (str_starts(s, volume) && str_ends(s, S("%")))
        return (Sign){ui->store.set.volume > 0 ? IC_VOLUME : IC_MUTED, S(""), CLAMP(ui->store.set.volume, 0.f, 1.f)};
    if (str_starts(s, speed) && str_ends(s, S("×")))
        return (Sign){IC_FORWARD, str_trim((Str){s.p + speed.n, s.n - speed.n}), -1};
    i64 at = str_find(skip, S("{}"));
    if (at >= 0 && s.n > skip.n - 2 && str_starts(s, (Str){skip.p, (size_t)at}) &&
        str_ends(s, (Str){skip.p + at + 2, skip.n - (size_t)at - 2}))
        return (Sign){IC_NEXT, str(arena_fmt(&ui->frame, "%.*s s", (int)(s.n - (skip.n - 2)), s.p + at)), -1};
    return (Sign){IC_CHECK, s, -1};
}

void toast_draw(Ui *ui, Rect limits, float v)
{
    Sign s = sign_of(ui);
    float h = UX(48), d = UX(32), bar = UX(150), most = limits.w - UX(32);
    float w = fminf(d + UX(8 + 12 + 22) + (s.level >= 0 ? bar : text_w(ui, FONT_BOLD, TS_LABEL, s.text)), most);
    float grow = 0.92f + 0.08f * v;
    Rect r = {roundf(limits.x + (limits.w - w * grow) / 2), roundf(limits.y + limits.h - h * v), w * grow, h};
    set_alpha(ui, v);
    gfx_shadow(ui->g, r, h / 2, UX(18), ui->t->shadow);
    gfx_rect(ui->g, r, h / 2, ui->t->text);
    float cy = r.y + h / 2, x = r.x + UX(8);
    gfx_rect(ui->g, (Rect){x, cy - d / 2, d, d}, d / 2, ui->t->accent);
    draw_icon(ui, s.icon, x + d / 2, cy, UX(20), ui->t->on_accent);
    x += d + UX(12);
    if (s.level >= 0) {
        float bh = UX(6), full = r.x + r.w - UX(22) - x, part = anim(ui, ID("toast-level"), s.level, 90);
        gfx_rect(ui->g, (Rect){x, cy - bh / 2, full, bh}, bh / 2, with_alpha(ui->t->bg, 0.22f));
        gfx_rect(ui->g, (Rect){x, cy - bh / 2, fmaxf(full * part, bh * (part > 0)), bh}, bh / 2, ui->t->bg);
    } else {
        draw_line(ui, FONT_BOLD, TS_LABEL, x, cy - text_h(ui, FONT_BOLD, TS_LABEL) / 2, r.x + r.w - UX(16) - x, ui->t->bg, s.text);
    }
    set_alpha(ui, 1);
}

// ---- numbers of a video ----
bool has_meta(Ui *ui, const XVideo *v) { return v->views >= 0 || fmt_published(ui, v->published).n; }

float meta_line(Ui *ui, float size, float x, float y, float w, Color c, const XVideo *v)
{
    float from = x, h = text_h(ui, FONT_REGULAR, size), cy = y + h / 2, ic = UX(size + 2);
    if (v->views >= 0) {
        if (v->live) {   // so many are watching right now
            float d = UX(7);
            gfx_rect(ui->g, (Rect){x, cy - d / 2, d, d}, d / 2, ui->t->accent);
            x += d + UX(6);
        }
        draw_icon(ui, IC_EYE, x + ic / 2, cy, ic, c);
        x += ic + UX(5);
        x += draw_line(ui, FONT_REGULAR, size, x, y, from + w - x, c, fmt_count(ui, v->views)) + UX(12);
    }
    Str when = fmt_published(ui, v->published);
    if (when.n && x + ic + UX(20) < from + w) {
        draw_icon(ui, IC_CLOCK, x + ic / 2, cy, ic * 0.94f, c);
        x += ic + UX(4);
        x += draw_line(ui, FONT_REGULAR, size, x, y, from + w - x, c, when);
    }
    return x - from;
}

void votes_bar(Ui *ui, Rect r, i64 likes, i64 dislikes)
{
    if (likes < 0 || dislikes < 0 || !(likes + dislikes))
        return;
    float part = (float)((double)likes / (double)(likes + dislikes)), gap = UX(2), cut = roundf((r.w - gap) * part);
    gfx_rect(ui->g, (Rect){r.x, r.y, cut, r.h}, r.h / 2, ui->t->accent);
    gfx_rect(ui->g, (Rect){r.x + cut + gap, r.y, fmaxf(r.w - cut - gap, r.h), r.h}, r.h / 2, ui->t->hover);
}
