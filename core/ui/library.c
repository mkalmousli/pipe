// What is kept on this device: history, saved videos, lists the viewer made, subscriptions.
#include <math.h>
#include <stdlib.h>
#include <strings.h>

#include "ui.h"

enum { L_HISTORY, L_SAVED, L_SUBS, L_LISTS };   // Page.tab; from L_LISTS on one for each list

static float channels(Ui *ui, const Items *l, float x, float y, float w)
{
    int cols = MAX(1, (int)(w / UX(300)));
    float gap = UX(12), h = UX(80), cw = (w - gap * (float)(cols - 1)) / (float)cols;
    for (int i = 0; i < l->n; i++) {
        const XVideo *v = &l->v[i]->v;
        Rect r = {x + (float)(i % cols) * (cw + gap), y + (float)(i / cols) * (h + gap), cw, h};
        if (r.y > 2 * ui->H || r.y + h < -ui->H)
            continue;
        u64 id = id_at(ID("channel"), (u64)i);
        u32 st = hit(ui, id, r, HIT_FOCUS | (i ? 0 : HIT_FIRST));
        float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 120);
        gfx_rect(ui->g, r, UX(RADIUS_CARD), mix_color(ui->t->surface, ui->t->raised, up));
        avatar(ui, r.x + UX(42), r.y + h / 2, UX(26), v->title);
        draw_line(ui, FONT_BOLD, TS_BODY, r.x + UX(82), r.y + (h - text_h(ui, FONT_BOLD, TS_BODY)) / 2, cw - UX(128),
                  ui->t->text, v->title);
        draw_icon(ui, IC_RIGHT, r.x + cw - UX(24), r.y + h / 2, UX(20), ui->t->text3);
        if (st & CLICKED)
            open_item(ui, l->v[i]);
    }
    return (float)((l->n + cols - 1) / cols) * (h + gap);
}

static int by_title(const void *a, const void *b)
{
    return strcasecmp((*(Item *const *)a)->v.title.p, (*(Item *const *)b)->v.title.p);
}

static int by_channel(const void *a, const void *b)
{
    int d = strcasecmp((*(Item *const *)a)->v.channel.p, (*(Item *const *)b)->v.channel.p);
    return d ? d : by_title(a, b);
}

static int by_length(const void *a, const void *b)
{
    i64 x = (*(Item *const *)a)->v.duration_s, y = (*(Item *const *)b)->v.duration_s;
    return (x > y) - (x < y);
}

// The same items in another order, for this frame.
static Items sorted(Ui *ui, const Items *l)
{
    static int (*const orders[])(const void *, const void *) = {NULL, by_title, by_channel, by_length};
    Items out = {.v = arena_alloc(&ui->frame, mul_size((size_t)MAX(l->n, 1), sizeof(Item *))), .n = l->n};
    if (l->n)
        memcpy(out.v, l->v, (size_t)l->n * sizeof *out.v);
    if (orders[ui->store.set.sort] && l->n > 1)
        qsort(out.v, (size_t)out.n, sizeof *out.v, orders[ui->store.set.sort]);
    return out;
}

static void open_tab(Ui *ui, Page *p, int tab)
{
    p->tab = tab;
    ui->clear_sure = false;
    scroll_to(&p->scroll, 0);
    ui_need(ui, 0);
}

static float tabs(Ui *ui, Page *p, float y)
{
    Store *s = &ui->store;
    float h = UX(40), x = ui->view.x + ui->pad, from;
    int group = ui->group;
    ui->group = GROUP_PAGE + 1;
    x -= area_begin(ui, &p->rows[1], (Rect){ui->view.x, y - UX(8), ui->view.w, h + UX(16)}, true);
    from = x;
    static const struct { int tab; TextId name; } fixed[] = {{L_HISTORY, T_HISTORY}, {L_SAVED, T_SAVED}, {L_SUBS, T_SUBSCRIPTIONS}};
    for (int i = 0; i < COUNT(fixed); i++)
        if (chip(ui, id_at(ID("library"), (u64)i), &x, y, T(fixed[i].name), p->tab == fixed[i].tab, true))
            open_tab(ui, p, fixed[i].tab);
    for (int i = 0; i < s->n_lists; i++) {
        Str name = str(arena_fmt(&ui->frame, "%s  %d", s->lists[i].name, s->lists[i].items.n));
        if (chip(ui, id_at(ID("library-list"), (u64)i), &x, y, name, p->tab == L_LISTS + i, true))
            open_tab(ui, p, L_LISTS + i);
    }
    area_end(ui, x - from + 2 * ui->pad);
    ui->group = group;
    return h + UX(20);
}

static float tools(Ui *ui, Page *p, const Items *l, float x, float y, float w)
{
    float h = UX(44), bx = x;
    int group = ui->group;
    ui->group = GROUP_PAGE + 2;
    if (p->tab != L_SUBS) {
        float bw = button_w(ui, IC_PLAY, T(T_PLAY_ALL));
        if (button(ui, ID("play-all"), (Rect){bx, y, bw, h}, IC_PLAY, T(T_PLAY_ALL), BTN_FILLED, 0)) {
            for (int i = MIN(l->n, STORE_QUEUE) - 1; i > 0; i--)
                if (!l->v[i]->v.is_list)
                    store_queue(&ui->store, l->v[i], true);
            open_item(ui, l->v[0]);
        }
        bx += bw + UX(8);
    }
    Str names[] = {T(T_SORT_NEW), T(T_SORT_TITLE), T(T_SORT_CHANNEL), T(T_SORT_LENGTH)};
    int now = ui->store.set.sort, pick = dropdown(ui, ID("library-sort"), &bx, y, names, p->tab == L_SUBS ? 2 : 4, now);
    if (pick >= 0) {
        ui->store.set.sort = pick;
        store_changed(&ui->store);
    }
    bool clears = p->tab == L_HISTORY;
    if (clears || p->tab >= L_LISTS) {
        Str label = T(ui->clear_sure ? T_CLEAR_SURE : clears ? T_CLEAR_HISTORY : T_DELETE_LIST);
        float bw = button_w(ui, IC_TRASH, label);
        if (bx + bw > x + w) {
            bx = x;
            y += h + UX(8);
        }
        if (button(ui, ID("list-delete"), (Rect){bx, y, bw, h}, IC_TRASH, label, ui->clear_sure ? BTN_FILLED : BTN_PLAIN, 0)) {
            if (ui->clear_sure && clears)
                store_clear_history(&ui->store);
            else if (ui->clear_sure)
                store_list_delete(&ui->store, p->tab - L_LISTS), p->tab = L_SAVED;
            ui->clear_sure = !ui->clear_sure;
            ui_need(ui, 0);
        }
        ui->group = group;
        return bx == x ? 2 * h + UX(28) : h + UX(20);
    }
    ui->group = group;
    return h + UX(20);
}

static const Items *kept(const Store *s, int tab)
{
    return tab == L_HISTORY ? &s->history : tab == L_SAVED ? &s->saved : tab == L_SUBS ? &s->subs : &s->lists[tab - L_LISTS].items;
}

void library_page(Ui *ui, Page *p)
{
    static const struct { Icon icon; TextId title, text; } empty[] = {
        {IC_CLOCK, T_NO_HISTORY, T_NO_HISTORY_TEXT}, {IC_SAVE, T_NO_SAVED, T_NO_SAVED_TEXT}, {IC_USER, T_NO_SUBS, T_NO_SUBS_TEXT}};
    Rect v = ui->view;
    Store *s = &ui->store;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    p->tab = CLAMP(p->tab, 0, L_LISTS + s->n_lists - 1);
    y += tabs(ui, p, y);
    Items l = sorted(ui, kept(s, p->tab));
    if (l.n) {
        y += tools(ui, p, &l, x, y, w);
        l = sorted(ui, kept(s, p->tab));   // a button there may have deleted what was shown
    }
    int kind = MIN(p->tab, L_LISTS);
    if (!l.n && kind == L_LISTS) {
        Rect r = {x, y, w, v.h * 0.6f};
        message(ui, r, IC_LIBRARY, T(T_EMPTY_LIST), T(T_NO_SAVED_TEXT), false);
        float bw = button_w(ui, IC_TRASH, T(T_DELETE_LIST));
        if (button(ui, ID("list-delete"), (Rect){x + (w - bw) / 2, y + r.h, bw, UX(44)}, IC_TRASH, T(T_DELETE_LIST), BTN_PLAIN, HIT_FIRST)) {
            store_list_delete(s, p->tab - L_LISTS);
            open_tab(ui, p, L_SAVED);
        }
        y += r.h + UX(44);
    } else if (!l.n) {
        message(ui, (Rect){x, y, w, v.h * 0.7f}, empty[kind].icon, T(empty[kind].title), T(empty[kind].text), false);
    } else if (kind == L_SUBS) {
        y += channels(ui, &l, x, y, w);
    } else {
        y += cards_grid(ui, id_at(ID("library-grid"), (u64)p->tab), &l, x, y, w, kind == L_HISTORY ? CARD_HISTORY : 0, false, NULL);
    }
    area_end(ui, y - top + UX(48));
}
