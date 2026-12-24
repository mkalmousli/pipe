// Buttons, chips, switches, placeholders and messages.
#include <math.h>

#include "ui.h"

float button_w(Ui *ui, int icon, Str label)
{
    float w = label.n ? text_w(ui, FONT_BOLD, TS_LABEL, label) + UX(32) : UX(40);
    return ceilf(icon >= 0 && label.n ? w + UX(24) : w);
}

bool button(Ui *ui, u64 id, Rect r, int icon, Str label, BtnStyle style, u32 flags)
{
    u32 st = hit(ui, id, r, HIT_FOCUS | flags);
    if (!visible(ui, r))
        return st & CLICKED;
    const Theme *t = ui->t;
    float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 120);
    Color bg = style == BTN_FILLED ? t->accent : style == BTN_QUIET ? with_alpha(t->raised, up) : t->raised;
    Color fg = style == BTN_FILLED ? t->on_accent : t->text;
    if (style == BTN_FILLED)
        bg = mix_color(bg, 0xffffffff, up * 0.18f);
    else if (style != BTN_QUIET)
        bg = mix_color(bg, t->hover, up);
    if (style == BTN_ON) {
        bg = mix_color(with_alpha(t->accent, 0.16f), with_alpha(t->accent, 0.26f), up);
        fg = t->accent_text;
    }
    gfx_rect(ui->g, r, r.h / 2, bg);
    float ic = UX(20), text = label.n ? text_w(ui, FONT_BOLD, TS_LABEL, label) : 0;
    float all = text + (icon >= 0 ? ic : 0) + (icon >= 0 && label.n ? UX(8) : 0);
    float x = r.x + fmaxf((r.w - all) / 2, UX(8));
    if (icon >= 0) {
        draw_icon(ui, (Icon)icon, x + ic / 2, r.y + r.h / 2, ic, fg);
        x += ic + UX(8);
    }
    if (label.n)
        draw_line(ui, FONT_BOLD, TS_LABEL, x, r.y + (r.h - text_h(ui, FONT_BOLD, TS_LABEL)) / 2, r.x + r.w - x - UX(6), fg,
                  label);
    return st & CLICKED;
}

bool icon_button(Ui *ui, u64 id, float cx, float cy, float size, Icon ic, Color c, u32 flags)
{
    float d = UX(size);
    Rect r = {roundf(cx - d / 2), roundf(cy - d / 2), d, d};
    u32 st = hit(ui, id, r, HIT_FOCUS | flags);
    float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 120);
    if (up > 0)
        gfx_rect(ui->g, r, d / 2, with_alpha(c, 0.14f * up));
    draw_icon(ui, ic, cx, cy, UX(fminf(24, size * 0.6f)), c);
    return st & CLICKED;
}

bool sound_button(Ui *ui, u64 id, float right, float cy, Color ink)
{
    bool on = ui->store.set.sound_only;
    float v = anim(ui, ID("sound-only"), on ? 1 : 0, 160), d = UX(40), cx = right - UX(22);
    gfx_rect(ui->g, (Rect){cx - d / 2, cy - d / 2, d, d}, d / 2, with_alpha(ui->t->accent, v));
    if (!icon_button(ui, id, cx, cy, 44, IC_SOUND, mix_color(ink, ui->t->on_accent, v), 0))
        return false;
    watch_sound_only(ui, !on);
    return true;
}

bool chip(Ui *ui, u64 id, float *x, float y, Str label, bool on, bool draw)
{
    float w = ceilf(text_w(ui, FONT_BOLD, TS_SMALL, label) + UX(28)), h = UX(34);
    Rect r = {*x, y, w, h};
    *x += w + UX(8);
    if (!draw)
        return false;
    u32 st = hit(ui, id, r, HIT_FOCUS);
    if (visible(ui, r)) {
        const Theme *t = ui->t;
        float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 120), sel = anim(ui, id_at(id, 1), on ? 1 : 0, 160);
        gfx_rect(ui->g, r, h / 2, mix_color(mix_color(t->raised, t->hover, up), t->accent, sel));
        draw_text_mid(ui, FONT_BOLD, TS_SMALL, r, mix_color(t->text, t->on_accent, sel), label);
    }
    return st & CLICKED;
}

void draw_toggle(Ui *ui, u64 id, float x, float cy, bool on)
{
    const Theme *t = ui->t;
    float v = anim(ui, id_at(id, 7), on ? 1 : 0, 180), w = UX(44), h = UX(26), k = UX(20);
    gfx_rect(ui->g, (Rect){x, cy - h / 2, w, h}, h / 2, mix_color(t->hover, t->accent, v));
    gfx_rect(ui->g, (Rect){x + UX(3) + (w - k - UX(6)) * v, cy - k / 2, k, k}, k / 2, mix_color(t->text2, t->on_accent, v));
}

bool toggle_row(Ui *ui, u64 id, Rect r, TextId title, TextId text, bool on)
{
    u32 st = hit(ui, id, r, HIT_FOCUS);
    if (visible(ui, r)) {
        float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 120), x = r.x + UX(20), w = r.w - UX(104);
        if (up > 0)
            gfx_rect(ui->g, r, UX(RADIUS_CARD), with_alpha(ui->t->hover, 0.5f * up));
        float y = r.y + (r.h - text_h(ui, FONT_BOLD, TS_BODY) - text_h(ui, FONT_REGULAR, TS_SMALL) - UX(2)) / 2;
        draw_line(ui, FONT_BOLD, TS_BODY, x, y, w, ui->t->text, T(title));
        draw_line(ui, FONT_REGULAR, TS_SMALL, x, y + text_h(ui, FONT_BOLD, TS_BODY) + UX(2), w, ui->t->text2, T(text));
        draw_toggle(ui, id, r.x + r.w - UX(64), r.y + r.h / 2, on);
    }
    return st & CLICKED;
}

// Placeholders breathe slowly; they ask for frames only while they are in sight.
void skeleton(Ui *ui, Rect r, float radius)
{
    if (!visible(ui, r))
        return;
    float t = (float)(ui->now / 1000000 % 1600) / 1600;
    float wave = 0.5f + 0.5f * cosf(6.2831853f * (t - r.x / fmaxf(ui->W, 1) * 0.35f));
    gfx_rect(ui->g, r, radius, mix_color(ui->t->skeleton, ui->t->raised, 0.55f * wave));
    ui_need(ui, 32000000);
}

// Channels come without pictures, so each gets a letter in a colour of its own.
void avatar(Ui *ui, float cx, float cy, float r, Str name)
{
    static const Color tones[] = {0x3d6f76ff, 0x7a5b3bff, 0x5d6d3fff, 0x6d4f63ff, 0x46608aff, 0x84604eff, 0x3f7360ff, 0x6a5a85ff};
    Color c = tones[id_of(name.p ? name.p : "", name.n) % COUNT(tones)];
    gfx_rect(ui->g, (Rect){cx - r, cy - r, 2 * r, 2 * r}, r, c);
    const char *p = name.p, *end = name.n ? name.p + name.n : name.p;
    u32 cp = 0;
    while (p < end && (cp = utf8_next(&p, end)) < 128 && !(cp >= '0' && cp <= '9') && !((cp | 32) >= 'a' && (cp | 32) <= 'z'))
        cp = 0;
    if (!cp)
        return;
    if (cp >= 'a' && cp <= 'z')
        cp -= 32;
    char out[4];
    size_t n = (size_t)utf8_put(out, cp);
    float size = r / ui->u * 0.95f;
    float w = text_w(ui, FONT_BOLD, size, (Str){out, n}), h = text_h(ui, FONT_BOLD, size);
    draw_text(ui, FONT_BOLD, size, cx - w / 2, cy - h / 2, 0xffffffff, (Str){out, n});
}

bool message(Ui *ui, Rect r, Icon ic, Str title, Str text, bool retry)
{
    float w = fminf(r.w, UX(420)), x = r.x + (r.w - w) / 2, lh = text_h(ui, FONT_BOLD, TS_HEAD);
    float th = draw_box(ui, FONT_REGULAR, TS_BODY, (Rect){x, 0, w, UX(200)}, 0, text, 4, false);
    float all = UX(64) + UX(16) + lh + UX(6) + th + (retry ? UX(64) : 0);
    float y = r.y + fmaxf(0, (r.h - all) * 0.42f), d = UX(64);
    gfx_rect(ui->g, (Rect){x + (w - d) / 2, y, d, d}, d / 2, ui->t->raised);
    draw_icon(ui, ic, x + w / 2, y + d / 2, UX(28), ui->t->accent_text);
    y += d + UX(16);
    draw_text_mid(ui, FONT_BOLD, TS_HEAD, (Rect){x, y, w, lh}, ui->t->text, title);
    y += lh + UX(6);
    float one = text_w(ui, FONT_REGULAR, TS_BODY, text);
    if (one <= w)
        draw_text_mid(ui, FONT_REGULAR, TS_BODY, (Rect){x, y, w, th}, ui->t->text2, text);
    else
        draw_box(ui, FONT_REGULAR, TS_BODY, (Rect){x, y, w, UX(200)}, ui->t->text2, text, 4, true);
    if (!retry)
        return false;
    y += th + UX(20);
    float bw = button_w(ui, IC_REFRESH, T(T_RETRY));
    return button(ui, ID("retry"), (Rect){x + (w - bw) / 2, y, bw, UX(44)}, IC_REFRESH, T(T_RETRY), BTN_FILLED, HIT_FIRST);
}

bool failure(Ui *ui, Rect r, XError e, const char *detail, Retry *again)
{
    TextId title, text;
    ui_error_text(e, &title, &text);
    bool due = retry_due(ui, again, e);
    Str soon = retry_text(ui, again), say = detail && detail[0] && e != XE_OFFLINE ? str(detail) : T(text);
    if (soon.n)
        say = str(arena_fmt(&ui->frame, "%s\n%s", say.p, soon.p));
    if (message(ui, r, e == XE_OFFLINE ? IC_GLOBE : IC_ALERT, T(title), say, true)) {
        *again = (Retry){0};
        return true;
    }
    return due;
}

int dropdown_picked(Ui *ui, u64 id)
{
    if (ui->picked != id)
        return -1;
    ui->picked = 0;
    ui_need(ui, 0);
    return ui->picked_at;
}

int dropdown(Ui *ui, u64 id, float *x, float y, const Str *names, int n, int now)
{
    now = CLAMP(now, 0, n - 1);
    float h = UX(44), w = text_w(ui, FONT_BOLD, TS_LABEL, names[now]) + UX(60);
    Rect r = {*x, y, w, h};
    u32 st = hit(ui, id, r, HIT_FOCUS);
    float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 120);
    gfx_rect(ui->g, r, UX(12), mix_color(ui->t->raised, ui->t->hover, up));
    draw_line(ui, FONT_BOLD, TS_LABEL, r.x + UX(16), y + (h - text_h(ui, FONT_BOLD, TS_LABEL)) / 2, w - UX(52), ui->t->text, names[now]);
    draw_icon(ui, IC_DOWN, r.x + w - UX(22), y + h / 2, UX(18), ui->t->text2);
    *x += w + UX(8);
    if (st & CLICKED)
        menu_choice(ui, id, names, n, now, r);
    return dropdown_picked(ui, id);
}

float heading(Ui *ui, float x, float y, Str s)
{
    draw_line(ui, FONT_BOLD, TS_HEAD, x, y, ui->view.x + ui->view.w - x - ui->pad, ui->t->text, s);
    return text_h(ui, FONT_BOLD, TS_HEAD);
}

void search_box(Ui *ui, Rect r)
{
    const Theme *t = ui->t;
    Field *f = &ui->field;
    u64 id = ID("search-box");
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_GRAB | HIT_QUIET | (f->active ? HIT_NO_RING : 0));
    float up = anim(ui, id, st & HOT ? 1 : 0, 120);
    gfx_rect(ui->g, r, r.h / 2, mix_color(t->surface, t->raised, up));
    gfx_border(ui->g, r, r.h / 2, fmaxf(1, UX(f->active ? 2 : 1)), f->active ? t->accent : t->line);
    float cy = r.y + r.h / 2;
    draw_icon(ui, IC_SEARCH, r.x + UX(24), cy, UX(20), f->active ? t->accent_text : t->text2);
    bool clear = f->len > 0;
    field_draw(ui, (Rect){r.x + UX(44), r.y, r.w - UX(clear ? 92 : 64), r.h}, TS_BODY);
    if ((st & (CLICKED | HELD)) && !f->active) {
        // The page behind it may be another one: go there with the box ready to type.
        if (page_top(ui)->kind == PG_SEARCH)
            field_activate(ui, true);
        else if (st & CLICKED)
            nav_tab(ui, PG_SEARCH);
    }
    if (clear && icon_button(ui, ID("search-clear"), r.x + r.w - UX(26), cy, 34, IC_CLOSE, t->text2, HIT_QUIET)) {
        field_set(f, S(""));
        if (page_top(ui)->kind == PG_SEARCH)
            field_activate(ui, true);
    }
}
