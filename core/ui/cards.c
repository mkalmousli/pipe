// Video cards in grids and rows. Only what is in sight is drawn; what lies up to one screen beyond is
// registered as well, so that the focus can move on and pull the page along.
#include <math.h>

#include "ui.h"

int grid_columns(const Ui *ui, float w)
{
    float gap = UX(20), least = UX(ui->tv ? 236 : 288);
    return CLAMP((int)((w + gap) / (least + gap)), 1, 8);
}

float card_h(Ui *ui, float w)
{
    return ceilf(w * 9 / 16 + UX(12) + 2 * text_h(ui, FONT_BOLD, TS_BODY) + UX(6) + 2 * text_h(ui, FONT_REGULAR, TS_SMALL) +
                 UX(4));
}

static void badge(Ui *ui, float right, float bottom, Str s, bool strong)
{
    float w = text_w(ui, FONT_BOLD, TS_TINY, s) + UX(12), h = text_h(ui, FONT_BOLD, TS_TINY) + UX(4);
    Rect r = {right - w, bottom - h, w, h};
    gfx_rect(ui->g, r, UX(5), strong ? ui->t->accent : 0x0a0c0dd8);
    draw_text_mid(ui, FONT_BOLD, TS_TINY, r, strong ? ui->t->on_accent : 0xffffffff, s);
}

void card_picture(Ui *ui, Rect r, const Item *it, float radius)
{
    const XVideo *v = &it->v;
    draw_picture(ui, r, radius, v->thumb, ui->t->skeleton);
    if (!v->thumb.n)
        avatar(ui, r.x + r.w / 2, r.y + r.h / 2, r.h * 0.26f, v->channel.n ? v->channel : v->title);
    float m = UX(8);
    if (v->live || v->is_list || v->duration_s > 0)
        badge(ui, r.x + r.w - m, r.y + r.h - m, v->live ? T(T_LIVE) : v->is_list ? T(T_LIST) : fmt_time(ui, v->duration_s),
              v->live);
    const Item *seen = store_history(&ui->store, item_key(v));
    if (seen && seen->pos_us > 0 && v->duration_s > 0) {
        float part = CLAMP((float)seen->pos_us / 1e6f / (float)v->duration_s, 0.02f, 1.f), h = UX(4);
        Rect bar = {r.x + m, r.y + r.h - UX(3) - h, r.w - 2 * m, h};
        gfx_rect(ui->g, bar, h / 2, 0xffffff50);
        gfx_rect(ui->g, (Rect){bar.x, bar.y, bar.w * part, h}, h / 2, ui->t->accent);
    }
}

static void react(Ui *ui, u32 st, const Item *it, int place, Rect pic)
{
    if (st & CLICKED) {   // the video grows out of this picture
        ui->mo.hero = pic;
        ui->mo.hero_tick = ui->tick;
    }
    if (st & CLICKED)
        open_item(ui, it);
    if (st & MENU)
        menu_video(ui, it, place, ui->in.click_x, ui->in.click_y);
}

static void card(Ui *ui, u64 id, float x, float y, float w, const Item *it, int place, bool first, float in)
{
    Rect r = {x, y, w, card_h(ui, w)}, pic = {x, y, w, roundf(w * 9 / 16)};
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_LONG | (first ? HIT_FIRST : 0));
    if (visible(ui, r)) {
        const Theme *t = ui->t;
        const XVideo *v = &it->v;
        float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 140), m = UX(6);
        if (up > 0)
            gfx_rect(ui->g, inset(r, -m, -m), UX(RADIUS_CARD) + m, with_alpha(t->raised, up * 0.7f));
        if (in < 1) {   // new cards rise into their places one after the other
            pic.y += roundf(UX(26) * (1 - in));
            set_alpha(ui, in);
        }
        float held = touch_ui(ui) ? 0.03f * up : 0;
        float grow = ui->tv ? 0.022f * up : 0;   // to somebody across the room the chosen one comes forward
        Rect at = inset(pic, pic.w * (held - grow), pic.h * (held - grow));
        if (up > 0 && !touch_ui(ui))
            gfx_shadow(ui->g, at, UX(RADIUS_CARD), UX(18), with_alpha(t->shadow, 0.8f * up));
        card_picture(ui, at, it, UX(RADIUS_CARD));
        float ty = pic.y + pic.h + UX(12), line = text_h(ui, FONT_REGULAR, TS_SMALL);
        ty += draw_box(ui, FONT_BOLD, TS_BODY, (Rect){x, ty, w, UX(60)}, t->text, v->title.n ? v->title : v->url, 2, true);
        ty += UX(6);
        if (v->channel.n && !v->is_list) {
            draw_line(ui, FONT_REGULAR, TS_SMALL, x, ty, w, t->text2, v->channel);
            ty += line;
        }
        meta_line(ui, TS_SMALL, x, ty, w, t->text3, v);
        if (in < 1)
            set_alpha(ui, 1);
    }
    react(ui, st, it, place, pic);
}

static void placeholder(Ui *ui, float x, float y, float w)
{
    float h = roundf(w * 9 / 16);
    skeleton(ui, (Rect){x, y, w, h}, UX(RADIUS_CARD));
    skeleton(ui, (Rect){x, y + h + UX(16), w * 0.86f, UX(14)}, UX(7));
    skeleton(ui, (Rect){x, y + h + UX(38), w * 0.5f, UX(12)}, UX(6));
}

float placeholder_grid(Ui *ui, float x, float y, float w, int rows)
{
    int cols = grid_columns(ui, w);
    float gap = UX(20), cw = floorf((w - gap * (float)(cols - 1)) / (float)cols), step = card_h(ui, cw) + UX(24);
    if (rows > 1 && !ui->mo.inert)
        ui->mo.waited = ui->tick;
    for (int i = 0; i < rows * cols; i++)
        placeholder(ui, x + (float)(i % cols) * (cw + gap), y + (float)(i / cols) * step, cw);
    return (float)rows * step;
}

float cards_grid(Ui *ui, u64 id, const Items *l, float x, float y, float w, int place, bool more, bool *reached)
{
    int cols = grid_columns(ui, w);
    float gap = UX(20), cw = floorf((w - gap * (float)(cols - 1)) / (float)cols), step = card_h(ui, cw) + UX(24);
    int rows = (l->n + cols - 1) / cols;
    if (touch_ui(ui) && ui->mo.waited && ui->tick - ui->mo.waited <= 2 && !ui->mo.inert && l->n)
        ui->mo.born = ui->now, ui->mo.waited = 0;
    int from = MAX((int)floorf((-ui->H - y) / step), 0), to = MIN((int)ceilf((2 * ui->H - y) / step), rows);
    for (int i = from * cols; i < MIN(to * cols, l->n); i++)
        card(ui, id_at(id, (u64)i), x + (float)(i % cols) * (cw + gap), y + (float)(i / cols) * step, cw, l->v[i], place, i == 0,
             ui->mo.born ? rise(ui, i) : 1);
    float h = (float)rows * step;
    if (more) {
        if (reached && y + h < 2.5f * ui->H)
            *reached = true;
        int filled = l->n % cols;   // the last line is completed with placeholders
        for (int i = filled; filled && i < cols; i++)
            placeholder(ui, x + (float)i * (cw + gap), y + h - step, cw);
        h += placeholder_grid(ui, x, y + h, w, 1);
    }
    return h;
}

float cards_row(Ui *ui, u64 id, const Items *l, Scroll *s, float y, int place)
{
    float gap = UX(16), cw = UX(ui->tv ? 252 : ui->wide ? 288 : 248), h = card_h(ui, cw);
    Rect view = {ui->view.x, y - UX(8), ui->view.w, h + UX(16)};
    int group = ui->group;
    ui->group = (int)(id % 100000) + GROUP_PAGE + 1;
    float off = area_begin(ui, s, view, true);
    for (int i = 0; i < l->n; i++) {
        float x = view.x + ui->pad + (float)i * (cw + gap) - off;
        if (x + cw > view.x - view.w && x < view.x + 2 * view.w)
            card(ui, id_at(id, (u64)i), x, y, cw, l->v[i], place, i == 0, 1);
    }
    area_end(ui, 2 * ui->pad + (float)l->n * (cw + gap) - gap);
    ui->group = group;
    return h;
}

float card_list(Ui *ui, u64 id, Rect r, const Item *it, int place, bool draw)
{
    float pw = fminf(UX(168), r.w * 0.42f), ph = roundf(pw * 9 / 16);
    float h = ph + UX(12);
    if (!draw)
        return h;
    r.h = ph;
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_LONG);
    if (visible(ui, r)) {
        float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 140), x = r.x + pw + UX(12), w = r.w - pw - UX(16);
        if (up > 0)
            gfx_rect(ui->g, inset(r, -UX(4), -UX(4)), UX(RADIUS_CARD), with_alpha(ui->t->raised, up * 0.7f));
        card_picture(ui, (Rect){r.x, r.y, pw, ph}, it, UX(10));
        float y = r.y + UX(1);
        y += draw_box(ui, FONT_BOLD, TS_LABEL, (Rect){x, y, w, ph}, ui->t->text, it->v.title, 2, true) + UX(4);
        draw_line(ui, FONT_REGULAR, TS_TINY, x, y, w, ui->t->text2, it->v.channel);
        meta_line(ui, TS_TINY, x, y + text_h(ui, FONT_REGULAR, TS_TINY) + UX(2), w, ui->t->text3, &it->v);
    }
    react(ui, st, it, place, (Rect){r.x, r.y, pw, ph});
    return h;
}
