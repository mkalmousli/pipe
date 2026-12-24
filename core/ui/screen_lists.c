// A channel or playlist, and the library of this device.
#include <math.h>

#include "ui.h"

void list_page(Ui *ui, Page *p)
{
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    if (!p->asked)
        page_ask(ui, p);
    Str name = p->about ? p->about->v.title.n ? p->about->v.title : p->about->v.channel : S("");
    float d = UX(ui->wide ? 72 : 56), th = text_h(ui, FONT_BOLD, TS_TITLE);
    XVideo about = p->about ? p->about->v : (XVideo){0};
    if (!about.channel_url.n)
        about.channel_url = str(p->query);
    if (!about.channel.n)
        about.channel = name;
    bool sub = store_has_sub(&ui->store, about.channel_url);
    Str label = T(sub ? T_SUBSCRIBED : T_SUBSCRIBE);
    float bw = button_w(ui, sub ? IC_CHECK : -1, label), tw = w - d - UX(16) - (ui->wide ? bw + UX(16) : 0);
    avatar(ui, x + d / 2, y + d / 2, d / 2, name);
    float sh = text_h(ui, FONT_REGULAR, TS_SMALL), ty = y + (d - th - sh - UX(4)) / 2;
    draw_line(ui, FONT_BOLD, TS_TITLE, x + d + UX(16), ty, tw, ui->t->text, name.n ? name : str(p->query));
    if (about.channel.n && !str_eq(about.channel, name))
        draw_line(ui, FONT_REGULAR, TS_SMALL, x + d + UX(16), ty + th + UX(4), tw, ui->t->text2, about.channel);
    Rect b = {ui->wide ? x + w - bw : x, ui->wide ? y + (d - UX(44)) / 2 : y + d + UX(16), bw, UX(44)};
    if (button(ui, ID("list-sub"), b, sub ? IC_CHECK : -1, label, sub ? BTN_ON : BTN_FILLED, 0))
        ui_toast(ui, store_toggle_sub(&ui->store, &about) ? T_NOW_SUBSCRIBED : T_NOW_UNSUBSCRIBED);
    y += d + (ui->wide ? 0 : UX(60)) + UX(24);
    bool reached = false;
    Rect rest = {x, y, w, fmaxf(v.h * 0.6f, UX(260))};
    if (p->items.n) {
        y += cards_grid(ui, ID("list"), &p->items, x, y, w, 0, p->more && !p->error, &reached);
        if (reached)
            page_ask(ui, p);
    } else if (p->error) {
        if (failure(ui, rest, p->error, p->message))
            page_retry(ui, p);
        y += rest.h;
    } else if (!p->asked || p->ticket) {
        y += placeholder_grid(ui, x, y, w, 3);
    } else {
        message(ui, rest, IC_LIBRARY, T(T_EMPTY_LIST), S(""), false);
        y += rest.h;
    }
    area_end(ui, y - top + UX(48));
}

static float channels(Ui *ui, float x, float y, float w)
{
    const Items *l = &ui->store.subs;
    int cols = MAX(1, (int)(w / UX(320)));
    float gap = UX(12), h = UX(72), cw = (w - gap * (float)(cols - 1)) / (float)cols;
    for (int i = 0; i < l->n; i++) {
        const XVideo *v = &l->v[i]->v;
        Rect r = {x + (float)(i % cols) * (cw + gap), y + (float)(i / cols) * (h + gap), cw, h};
        if (r.y > 2 * ui->H || r.y + h < -ui->H)
            continue;
        u64 id = id_at(ID("channel"), (u64)i);
        u32 st = hit(ui, id, r, HIT_FOCUS | (i ? 0 : HIT_FIRST));
        float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 120);
        gfx_rect(ui->g, r, UX(RADIUS_CARD), mix_color(ui->t->surface, ui->t->raised, up));
        avatar(ui, r.x + UX(38), r.y + h / 2, UX(22), v->title);
        draw_line(ui, FONT_BOLD, TS_BODY, r.x + UX(74), r.y + (h - text_h(ui, FONT_BOLD, TS_BODY)) / 2, cw - UX(120),
                  ui->t->text, v->title);
        draw_icon(ui, IC_RIGHT, r.x + cw - UX(24), r.y + h / 2, UX(20), ui->t->text3);
        if (st & CLICKED)
            open_item(ui, l->v[i]);
    }
    return (float)((l->n + cols - 1) / cols) * (h + gap);
}

void library_page(Ui *ui, Page *p)
{
    static const TextId names[] = {T_HISTORY, T_SAVED, T_SUBSCRIPTIONS};
    static const struct { Icon icon; TextId title, text; } empty[] = {
        {IC_CLOCK, T_NO_HISTORY, T_NO_HISTORY_TEXT}, {IC_SAVE, T_NO_SAVED, T_NO_SAVED_TEXT}, {IC_USER, T_NO_SUBS, T_NO_SUBS_TEXT}};
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad, cx = x;
    p->tab = CLAMP(p->tab, 0, 2);
    int group = ui->group;
    ui->group = GROUP_PAGE + 1;
    for (int i = 0; i < 3; i++)
        if (chip(ui, id_at(ID("library"), (u64)i), &cx, y, T(names[i]), p->tab == i, true) && p->tab != i) {
            p->tab = i;
            scroll_to(&p->scroll, 0);
            ui_need(ui, 0);
        }
    ui->group = group;
    y += UX(34 + 24);
    const Items *l = p->tab == 0 ? &ui->store.history : p->tab == 1 ? &ui->store.saved : &ui->store.subs;
    if (!l->n)
        message(ui, (Rect){x, y, w, v.h * 0.7f}, empty[p->tab].icon, T(empty[p->tab].title), T(empty[p->tab].text), false);
    else if (p->tab == 2)
        y += channels(ui, x, y, w);
    else
        y += cards_grid(ui, id_at(ID("library-grid"), (u64)p->tab), l, x, y, w, p->tab == 0 ? CARD_HISTORY : 0, false, NULL);
    area_end(ui, y - top + UX(48));
}
