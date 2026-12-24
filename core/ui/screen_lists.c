// A channel or playlist.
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
        if (failure(ui, rest, p->error, p->message, &p->retry))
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
