// A video on a TV. The picture fills the screen; a panel comes beside it with what is next, comments, chapters or the
// description while it plays on, and further down are rows of videos over the running picture.
#include <math.h>

#include "ui.h"

#define PANEL_W 344
#define GAP 26

Rect tv_panel_rect(const Ui *ui) { return (Rect){ui->W - UX(PANEL_W + GAP), UX(GAP + 6), UX(PANEL_W), ui->H - UX(2 * GAP + 12)}; }

bool tv_menu_beside(const Ui *ui)
{
    MenuKind k = ui->menu.kind;
    return ui->tv && watch_shown(ui) &&
           (k == MENU_PLAYER || k == MENU_QUALITY || k == MENU_SPEED || k == MENU_CAPTIONS || k == MENU_CHAPTERS || k == MENU_SLEEP);
}

void tv_panel(Ui *ui, int panel)
{
    Watch *w = &ui->w;
    Page *p = page_watch(ui);
    bool closes = w->panel == panel;
    int was = w->panel;
    w->panel = closes ? PANEL_NONE : panel;
    if (p) {
        scroll_to(&p->scroll, 0);
        p->rows[2] = (Scroll){0};
    }
    u64 opener = was == PANEL_COMMENTS ? ID("panel-comments") : was == PANEL_NEXT ? ID("panel-next") : ID("play");
    focus_set(ui, closes ? opener : id_at(ID("panel-tab"), (u64)panel));
    watch_controls(ui);
    ui_need(ui, 0);
}

static float chapters(Ui *ui, float x, float y, float w)
{
    const Watch *k = &ui->w;
    int at = watch_chapter(ui, watch_position(ui));
    float h = UX(48), top = y;
    for (int i = 0; i < k->n_chapters; i++, y += h + UX(4)) {
        Rect r = {x, y, w, h};
        u64 id = id_at(ID("chapter"), (u64)i);
        u32 st = hit(ui, id, r, HIT_FOCUS | (i == at ? HIT_ENTRY : 0));
        float up = anim(ui, id, i == at ? 1 : st & (HOT | HELD | FOCUSED) ? 0.6f : 0, 120), ty = y + (h - text_h(ui, FONT_BOLD, TS_LABEL)) / 2;
        gfx_rect(ui->g, r, UX(10), with_alpha(ui->t->raised, up));
        draw_text(ui, FONT_BOLD, TS_LABEL, x + UX(12), ty, i == at ? ui->t->accent_text : ui->t->text2, fmt_time(ui, k->chapters[i].at_us / 1000000));
        draw_line(ui, FONT_BOLD, TS_LABEL, x + UX(76), ty, w - UX(88), ui->t->text, str(k->chapters[i].title));
        if (st & CLICKED)
            watch_seek(ui, k->chapters[i].at_us);
    }
    return y - top;
}

static void panel_draw(Ui *ui, Page *p, Rect r)
{
    static const struct { int panel; TextId name; } tabs[] = {
        {PANEL_NEXT, T_UP_NEXT}, {PANEL_COMMENTS, T_COMMENTS}, {PANEL_CHAPTERS, T_CHAPTERS}, {PANEL_ABOUT, T_ABOUT}};
    Watch *w = &ui->w;
    gfx_rect(ui->g, r, UX(18), ui->t->surface);
    float in = UX(18), x = r.x + in, width = r.w - 2 * in, head = UX(68);
    int group = ui->group;
    ui->group = GROUP_PAGE + 1;
    Rect bar = {r.x + UX(6), r.y + UX(6), r.w - UX(12), head - UX(6)};
    float cx = x - area_begin(ui, &p->rows[3], bar, true), from = cx;
    for (int i = 0; i < COUNT(tabs); i++) {
        if (tabs[i].panel == PANEL_CHAPTERS && !w->n_chapters)
            continue;
        u64 id = id_at(ID("panel-tab"), (u64)tabs[i].panel);
        bool pressed = chip(ui, id, &cx, r.y + UX(16), T(tabs[i].name), w->panel == tabs[i].panel, true);
        if (pressed && w->panel != tabs[i].panel) {
            w->panel = tabs[i].panel;
            p->rows[2] = (Scroll){0};
            ui_need(ui, 0);
        }
    }
    area_end(ui, cx - from + 2 * in);
    ui->group = GROUP_PAGE;
    Rect body = {r.x + UX(4), r.y + head, r.w - UX(8), r.h - head - UX(8)};
    float off = area_begin(ui, &p->rows[2], body, false), y = body.y + UX(8) - off, top = y;
    if (w->panel == PANEL_COMMENTS) {
        y += watch_remarks(ui, x, y, width, false);
    } else if (w->panel == PANEL_CHAPTERS && w->n_chapters) {
        y += chapters(ui, x, y, width);
    } else if (w->panel == PANEL_ABOUT) {
        y += draw_box(ui, FONT_BOLD, TS_HEAD, (Rect){x, y, width, UX(140)}, ui->t->text, w->video->v.title, 4, true) + UX(14);
        y += watch_actions(ui, x, y, width) + UX(18);
        y += watch_about(ui, x, y, width);
    } else {
        y += watch_related_list(ui, x, y, width);
    }
    area_end(ui, y - top + UX(24));
    ui->group = group;
}

// Rows of videos over the lower half of the picture, and then as many as there are.
static float below(Ui *ui, Page *p, float x, float y, float w)
{
    const Store *s = &ui->store;
    Watch *k = &ui->w;
    float top = y;
    if (s->queue.n) {
        y += heading(ui, x, y, T(T_QUEUE)) + UX(12);
        y += cards_row(ui, ID("queue-row"), &s->queue, &p->rows[0], y, CARD_QUEUE) + UX(22);
    }
    if (k->related.n) {
        y += heading(ui, x, y, T(T_RELATED)) + UX(12);
        y += cards_row(ui, ID("related-row"), &k->related, &p->rows[1], y, CARD_FEED) + UX(22);
    } else if (!k->related_done) {
        y += placeholder_grid(ui, x, y, w, 1);
    }
    y += draw_box(ui, FONT_BOLD, TS_TITLE, (Rect){x, y, w, UX(120)}, ui->t->text, k->video->v.title, 2, true) + UX(14);
    y += watch_actions(ui, x, y, w) + UX(18);
    float bx = x;
    static const struct { int panel; TextId name; Icon icon; } more[] = {
        {PANEL_COMMENTS, T_COMMENTS, IC_COMMENT}, {PANEL_CHAPTERS, T_CHAPTERS, IC_LIBRARY}, {PANEL_ABOUT, T_ABOUT, IC_MORE}};
    for (int i = 0; i < COUNT(more); i++) {
        if (more[i].panel == PANEL_CHAPTERS && !k->n_chapters)
            continue;
        float bw = button_w(ui, (int)more[i].icon, T(more[i].name));
        if (button(ui, id_at(ID("open-panel"), (u64)i), (Rect){bx, y, bw, UX(44)}, (int)more[i].icon, T(more[i].name), BTN_PLAIN, 0))
            tv_panel(ui, more[i].panel);
        bx += bw + UX(10);
    }
    y += UX(72);
    if (s->feed.n) {
        y += heading(ui, x, y, T(T_FOR_YOU)) + UX(16);
        y += cards_grid(ui, ID("more-feed"), &s->feed, x, y, w, CARD_FEED, false, NULL);
    }
    return y - top;
}

void tv_watch(Ui *ui, Page *p)
{
    Watch *w = &ui->w;
    Rect v = ui->view, side = tv_panel_rect(ui);
    bool open = w->panel || tv_menu_beside(ui);
    float t = smooth(anim(ui, ID("beside"), open ? 1 : 0, 240));
    if (t > 0) {
        float sw = side.x - UX(2 * GAP), sh = roundf(sw * 9 / 16);
        Rect small = {UX(GAP), roundf(fmaxf(UX(GAP), (v.h - sh) / 2 - UX(28))), sw, sh};
        Rect pic = {roundf(v.x + (small.x - v.x) * t), roundf(v.y + (small.y - v.y) * t), roundf(v.w + (sw - v.w) * t),
                    roundf(v.h + (sh - v.h) * t)};
        player_draw(ui, pic);
        if (!w->video)
            return;
        set_alpha(ui, t);
        float y = small.y + sh + UX(16);
        y += draw_box(ui, FONT_BOLD, TS_HEAD, (Rect){small.x, y, sw, UX(80)}, ui->t->text, w->video->v.title, 2, true) + UX(4);
        draw_line(ui, FONT_REGULAR, TS_LABEL, small.x, y, sw, ui->t->text2, w->video->v.channel);
        set_alpha(ui, 1);
        if (w->panel) {
            side.x += roundf((v.w - side.x) * (1 - t));
            panel_draw(ui, p, side);
        }
        return;
    }
    float off = area_begin(ui, &p->scroll, v, false), x = v.x + ui->pad, width = v.w - 2 * ui->pad, rest = v.h * 0.5f;
    int from = ui->n_hits;
    player_draw(ui, v);
    if (!w->video) {
        area_end(ui, v.h);
        return;
    }
    for (int i = from; i < ui->n_hits && ui->focus; i++)
        if (ui->hits[i].id == ui->focus && p->scroll.target > 0)
            scroll_to(&p->scroll, 0), ui_need(ui, 0);
    float in = CLAMP(off / rest, 0.f, 1.f), deep = CLAMP((off - rest) / (v.h * 0.6f), 0.f, 1.f);
    if (in > 0) {   // the first row lets the video be seen, further down the text must be readable
        float a = 0.62f * in + 0.3f * deep;
        gfx_rect(ui->g, v, 0, with_alpha(ui->t->bg, a));
        gfx_gradient(ui->g, (Rect){v.x, v.y + v.h * 0.25f, v.w, v.h * 0.75f}, 0, with_alpha(ui->t->bg, 0), with_alpha(ui->t->bg, 0.8f * in));
    }
    float y = v.y + v.h + UX(16) - off, top = y;
    if (controls_up(ui) && !w->error && !w->next_at) {
        y += below(ui, p, x, y, width);
        for (int i = from; i < ui->n_hits; i++)   // once the focus is there, the rows come up
            if (ui->hits[i].id == ui->focus && ui->hits[i].group >= GROUP_PAGE && p->scroll.target < rest)
                scroll_to(&p->scroll, rest), ui_need(ui, 0);
    } else {
        y += v.h;
    }
    area_end(ui, v.h + UX(16) + y - top + UX(48));
}
