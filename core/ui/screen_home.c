#include <math.h>

#include "ui.h"

// Before anything was watched the site has nothing to go by: a few topics give it a start.
static void topics(Ui *ui, float y)
{
    float x = ui->view.x + ui->pad, right = ui->view.x + ui->view.w - ui->pad, from = x;
    for (int i = 0; i < UI_TOPICS; i++) {
        Str name = topic_name(ui->lang, i);
        float end = x;
        chip(ui, 0, &end, y, name, false, false);
        if (end - UX(8) > right && x > from) {
            x = from;
            y += UX(44);
        }
        if (chip(ui, id_at(ID("topic"), (u64)i), &x, y, name, ui->store.topics & (1u << i), true)) {
            ui->store.topics ^= 1u << i;
            store_changed(&ui->store);
            feed_restart(ui);
        }
    }
}

static void welcome(Ui *ui, float y)
{
    float w = fminf(ui->view.w - 2 * ui->pad, UX(720)), x = ui->view.x + ui->pad;
    y += ui->view.h * 0.1f;
    float size = ui->wide ? TS_DISPLAY + 8 : TS_DISPLAY - 4;
    y += draw_box(ui, FONT_BOLD, size, (Rect){x, y, w, UX(200)}, ui->t->text, T(T_WELCOME), 3, true) + UX(12);
    y += draw_box(ui, FONT_REGULAR, TS_BODY + 1, (Rect){x, y, fminf(w, UX(520)), UX(200)}, ui->t->text2, T(T_WELCOME_TEXT), 5, true);
    y += UX(28);
    if (!ui->wide || ui->tv) {
        float bw = button_w(ui, IC_SEARCH, T(T_SEARCH));
        if (button(ui, ID("welcome-search"), (Rect){x, y, bw, UX(44)}, IC_SEARCH, T(T_SEARCH), BTN_FILLED, HIT_FIRST))
            nav_tab(ui, PG_SEARCH);
        y += UX(44 + 24);
    }
    topics(ui, y);
}

// Pulled down far enough, letting go looks for new videos.
static void pull_sign(Ui *ui, const Page *p)
{
    Rect v = ui->view;
    float part = fminf(1, -p->scroll.pos / UX(PULL_FAR)), d = UX(40) * part;
    if (ui->mo.refreshing && !feed_busy(ui) && ui->feed.started)
        ui->mo.refreshing = false;
    if (ui->mo.refreshing) {
        float at = (float)(ui->now / 1000000 % 1100) / 1100, w = v.w * 0.3f;
        gfx_rect(ui->g, (Rect){v.x - w + (v.w + w) * smooth(at), v.y, w, UX(3)}, UX(1.5f), ui->t->accent);
        ui_need(ui, 0);
    }
    if (part <= 0.05f)
        return;
    bool ready = part >= 1;
    float cx = v.x + v.w / 2, cy = v.y - p->scroll.pos / 2;
    gfx_rect(ui->g, (Rect){cx - d / 2, cy - d / 2, d, d}, d / 2, ready ? ui->t->accent : ui->t->raised);
    draw_icon(ui, IC_REFRESH, cx, cy, d * 0.55f, ready ? ui->t->on_accent : ui->t->text2);
}

void home_page(Ui *ui, Page *p)
{
    if (touch_ui(ui))
        pull_sign(ui, p);
    Rect v = ui->view;
    const Store *s = &ui->store;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    if (!s->topics && !s->subs.n && !s->history.n) {
        welcome(ui, y);
        area_end(ui, v.h);
        return;
    }
    y += sources_note(ui, x, y, w);
    if (s->feed.n) {
        bool reached = false, more = true;
        if (ui->feed.started && !feed_busy(ui)) {
            more = false;
            for (int i = 0; i < ui->feed.n; i++)
                more |= !ui->feed.src[i].done && !ui->feed.src[i].failed;
        }
        y += cards_grid(ui, ID("feed"), &s->feed, x, y, w, CARD_FEED, more && s->feed.n < PAGE_ITEMS, &reached);
        if (reached)
            feed_more(ui);
    } else if (!ui->feed.started || feed_busy(ui)) {
        y += placeholder_grid(ui, x, y, w, 3);
    } else {
        Rect r = {x, y, w, fmaxf(v.y + v.h - y, UX(260))};
        if (ui->feed.error ? failure(ui, r, ui->feed.error, NULL, &ui->feed_retry)
                           : message(ui, r, IC_HOME, T(T_EMPTY_FEED), T(T_EMPTY_FEED_TEXT), true))
            feed_restart(ui);
        y += r.h;
    }
    area_end(ui, y - top + UX(48));
}
