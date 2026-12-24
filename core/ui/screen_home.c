#include <math.h>

#include "ui.h"

static bool unfinished(const Item *it)
{
    i64 end = it->v.duration_s * 1000000;
    return end > 0 && it->pos_us > 10000000 && it->pos_us < end - end / 20;
}

static float continue_row(Ui *ui, Page *p, float y)
{
    Items l = {.v = arena_alloc(&ui->frame, 12 * sizeof(Item *))};
    for (int i = 0; i < ui->store.history.n && l.n < 12; i++)
        if (unfinished(ui->store.history.v[i]))
            l.v[l.n++] = ui->store.history.v[i];
    if (!l.n)
        return 0;
    float top = y;
    y += heading(ui, ui->view.x + ui->pad, y, T(T_CONTINUE)) + UX(16);
    y += cards_row(ui, ID("continue"), &l, &p->rows[0], y, CARD_HISTORY) + UX(32);
    return y - top;
}

// The topics are the mixer of this page: each one that is on adds its share.
static float topics(Ui *ui, Page *p, float y, bool wrap)
{
    float x = ui->view.x + ui->pad, right = ui->view.x + ui->view.w - ui->pad, h = UX(34);
    int group = ui->group;
    if (!wrap) {
        ui->group = GROUP_PAGE + 1;
        x -= area_begin(ui, &p->rows[1], (Rect){ui->view.x, y - UX(8), ui->view.w, h + UX(16)}, true);
    }
    float from = x;
    for (int i = 0; i < UI_TOPICS; i++) {
        Str name = topic_name(ui->lang, i);
        if (wrap) {
            float end = x;
            chip(ui, 0, &end, y, name, false, false);
            if (end - UX(8) > right && x > from) {
                x = from;
                y += h + UX(10);
            }
        }
        if (chip(ui, id_at(ID("topic"), (u64)i), &x, y, name, ui->store.topics & (1u << i), true)) {
            ui->store.topics ^= 1u << i;
            store_changed(&ui->store);
            feed_restart(ui);
        }
    }
    if (!wrap) {
        area_end(ui, x - from + 2 * ui->pad);
        ui->group = group;
    }
    return y + h;
}

static void welcome(Ui *ui, Page *p, float y)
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
    topics(ui, p, y, true);
}

void home_page(Ui *ui, Page *p)
{
    Rect v = ui->view;
    const Store *s = &ui->store;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    if (!s->topics && !s->subs.n && !s->history.n) {
        welcome(ui, p, y);
        area_end(ui, v.h);
        return;
    }
    y += continue_row(ui, p, y);
    y += heading(ui, x, y, T(T_FOR_YOU)) + UX(14);
    y = topics(ui, p, y, false) + UX(20);
    if (s->feed.n) {
        bool reached = false, more = true;
        if (ui->feed.started && !feed_busy(ui)) {
            more = false;
            for (int i = 0; i < ui->feed.n; i++)
                more |= !ui->feed.src[i].done && !ui->feed.src[i].failed;
        }
        y += cards_grid(ui, ID("feed"), &s->feed, x, y, w, 0, more && s->feed.n < PAGE_ITEMS, &reached);
        if (reached)
            feed_more(ui);
    } else if (!ui->feed.started || feed_busy(ui)) {
        y += placeholder_grid(ui, x, y, w, 3);
    } else {
        Rect r = {x, y, w, fmaxf(v.y + v.h - y, UX(260))};
        if (ui->feed.error ? failure(ui, r, ui->feed.error, NULL)
                           : message(ui, r, IC_HOME, T(T_EMPTY_FEED), T(T_EMPTY_FEED_TEXT), true))
            feed_restart(ui);
        y += r.h;
    }
    area_end(ui, y - top + UX(48));
}
