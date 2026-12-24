// The page around the picture: title, channel, description, comments, more like this.
#include <math.h>

#include "ui.h"

static float actions(Ui *ui, float x, float y, float w)
{
    const Watch *k = &ui->w;
    const XVideo *v = &k->video->v;
    float top = y, d = UX(40), h = UX(40);
    bool sub = store_has_sub(&ui->store, v->channel_url), saved = items_find(&ui->store.saved, item_key(v)) >= 0;
    Str sub_label = T(sub ? T_SUBSCRIBED : T_SUBSCRIBE), save_label = T(saved ? T_SAVED : T_SAVE);
    float sw = v->channel_url.n ? button_w(ui, sub ? IC_CHECK : -1, sub_label) : 0;
    if (v->channel.n) {
        float name = fminf(text_w(ui, FONT_BOLD, TS_BODY, v->channel), w - d - sw - UX(36));
        Rect who = {x - UX(4), y - UX(4), d + name + UX(24), d + UX(8)};
        if (v->channel_url.n) {
            u32 st = hit(ui, ID("channel"), who, HIT_FOCUS);
            float up = anim(ui, ID("channel"), st & (HOT | HELD) ? 1 : 0, 120);
            gfx_rect(ui->g, who, who.h / 2, with_alpha(ui->t->raised, up));
            if (st & CLICKED)
                open_channel(ui, v);
        }
        avatar(ui, x + d / 2, y + d / 2, d / 2, v->channel);
        draw_line(ui, FONT_BOLD, TS_BODY, x + d + UX(10), y + (d - text_h(ui, FONT_BOLD, TS_BODY)) / 2, name, ui->t->text, v->channel);
        float bx = ui->wide ? x + d + name + UX(36) : x + w - sw;
        if (sw > 0 && button(ui, ID("sub"), (Rect){bx, y, sw, h}, sub ? IC_CHECK : -1, sub_label, sub ? BTN_ON : BTN_FILLED, 0))
            ui_toast(ui, store_toggle_sub(&ui->store, v) ? T_NOW_SUBSCRIBED : T_NOW_UNSUBSCRIBED);
    }
    float save = button_w(ui, IC_SAVE, save_label) + UX(8) + h, copy = button_w(ui, IC_LINK, T(T_COPY_LINK));
    bool beside = ui->wide && w > UX(620);
    if (!beside)
        y += h + UX(12);
    float bx = beside ? x + w - save - copy - UX(8) : x;
    if (button(ui, ID("save"), (Rect){bx, y, save - UX(8) - h, h}, saved ? IC_SAVED : IC_SAVE, save_label, saved ? BTN_ON : BTN_PLAIN, 0))
        ui_toast(ui, store_toggle_saved(&ui->store, k->video) ? T_NOW_SAVED : T_NOW_UNSAVED);
    Rect more = {bx + save - h, y, h, h};   // into a list
    if (button(ui, ID("save-to"), more, IC_PLUS, S(""), BTN_PLAIN, 0)) {
        menu_video(ui, k->video, 0, more.x + h / 2, more.y + h);
        ui->menu.kind = ui->store.n_lists ? MENU_LISTS : MENU_NEW_LIST;
    }
    if (button(ui, ID("copy"), (Rect){bx + save + UX(8), y, copy, h}, IC_LINK, T(T_COPY_LINK), BTN_PLAIN, 0)) {
        ui->host->set_clipboard(ui->host, v->url.p);
        ui_toast(ui, T_COPIED);
    }
    if (k->likes >= 0 || k->dislikes >= 0) {
        float lx = beside ? x : bx + save + copy + UX(24), cy = beside ? y + h + UX(24) : y + h / 2;
        const struct { Icon icon; i64 n; } votes[] = {{IC_LIKE, k->likes}, {IC_DISLIKE, k->dislikes}};
        if (!beside && lx + UX(150) > x + w)
            lx = x, cy = y + h + UX(24);
        for (int i = 0; i < 2; i++) {
            if (votes[i].n < 0)
                continue;
            draw_icon(ui, votes[i].icon, lx + UX(10), cy, UX(20), ui->t->text2);
            lx += UX(28);
            lx += draw_text(ui, FONT_BOLD, TS_LABEL, lx, cy - text_h(ui, FONT_BOLD, TS_LABEL) / 2, ui->t->text, fmt_count(ui, votes[i].n)) + UX(18);
        }
        y = fmaxf(y, cy + UX(14) - h);
    }
    return y + h - top;
}

static float description(Ui *ui, float x, float y, float w)
{
    Watch *k = &ui->w;
    Str text = str(k->description), meta = fmt_meta(ui, &k->video->v);
    float m = UX(16), mh = meta.n ? text_h(ui, FONT_BOLD, TS_LABEL) + UX(6) : 0;
    int lines = k->description_open ? 400 : 3;
    Rect body = {x + m, y + m + mh, w - 2 * m, UX(16000)};
    float th = text.n ? draw_box(ui, FONT_REGULAR, TS_LABEL, body, 0, text, lines, false) : 0;
    bool more = k->description_open || (text.n && draw_box(ui, FONT_REGULAR, TS_LABEL, body, 0, text, 4, false) > th + 1);
    float bh = more ? text_h(ui, FONT_BOLD, TS_SMALL) + UX(8) : 0;
    Rect r = {x, y, w, m * 2 + mh + th + bh};
    if (!text.n && !meta.n)
        return 0;
    u32 st = more ? hit(ui, ID("description"), r, HIT_FOCUS) : 0;
    float up = anim(ui, ID("description"), st & (HOT | HELD) ? 1 : 0, 120);
    gfx_rect(ui->g, r, UX(RADIUS_CARD), mix_color(ui->t->surface, ui->t->raised, up * 0.6f));
    draw_line(ui, FONT_BOLD, TS_LABEL, x + m, y + m, w - 2 * m, ui->t->text, meta);
    if (text.n)
        draw_box(ui, FONT_REGULAR, TS_LABEL, body, ui->t->text2, text, lines, true);
    if (more)
        draw_text(ui, FONT_BOLD, TS_SMALL, x + m, body.y + th + UX(8), ui->t->accent_text,
                  T(k->description_open ? T_SHOW_LESS : T_SHOW_MORE));
    if (st & CLICKED)
        k->description_open = !k->description_open;
    return r.h;
}

// "4:12 is where it clicked for me": the first time in a text, in seconds, or -1.
static i64 time_in(const char *s)
{
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9' || (p > s && ((p[-1] >= '0' && p[-1] <= '9') || p[-1] == ':' || p[-1] == '.')))
            continue;
        i64 all = 0, part = 0;
        int parts = 0, digits = 0;
        const char *q = p;
        for (;; q++) {
            if (*q >= '0' && *q <= '9' && digits < 3) {
                part = part * 10 + (*q - '0');
                digits++;
            } else if (*q == ':' && digits && parts < 2 && q[1] >= '0' && q[1] <= '9' && (!parts || digits == 2)) {
                all = (all + part) * 60;
                part = digits = 0;
                parts++;
            } else {
                break;
            }
        }
        if (parts && digits == 2 && part < 60)
            return all + part;
    }
    return -1;
}

static float comments(Ui *ui, float x, float y, float w, bool titled)
{
    Watch *k = &ui->w;
    float top = y, d = UX(36), tx = x + d + UX(12), tw = w - d - UX(12);
    if (titled)
        y += heading(ui, x, y, T(T_COMMENTS)) + UX(16);
    if (!k->comments_asked && (!titled || y < ui->H * 1.2f) && (k->player.ops || k->final))
        watch_comments(ui);
    if (k->comments_w != w) {
        for (int i = 0; i < k->n_comments; i++)
            k->comments[i].h = 0;
        k->comments_w = w;
    }
    float nh = text_h(ui, FONT_BOLD, TS_SMALL) + UX(4);
    for (int i = 0; i < k->n_comments; i++) {
        Comment *c = &k->comments[i];
        if (c->h <= 0)
            c->h = nh + draw_box(ui, FONT_REGULAR, TS_LABEL, (Rect){tx, 0, tw, UX(4000)}, 0, str(c->text), 12, false) + UX(20) +
                   (c->likes > 0 ? nh : 0);
        Rect r = {x, y, w, c->h - UX(12)};
        // Text is something to stop at with a remote, or the rest of the page could not be reached.
        if (y < 2 * ui->H && y + c->h > -ui->H)
        {
            i64 at = time_in(c->text);
            u32 st = hit(ui, id_at(ID("comment"), (u64)i), r, HIT_QUIET | (ui->tv ? HIT_FOCUS : 0));
            if (at >= 0)   // a tap goes to that moment
                draw_text_right(ui, FONT_BOLD, TS_SMALL, x + w, y, ui->t->accent_text, str(arena_fmt(&ui->frame, "▶ %s", fmt_time(ui, at).p)));
            if (at >= 0 && (st & CLICKED)) {
                watch_seek(ui, at * 1000000);
                scroll_to(&page_top(ui)->scroll, 0);
            }
        }
        if (visible(ui, r)) {
            avatar(ui, x + d / 2, y + d / 2, d / 2, str(c->author));
            float used = draw_line(ui, FONT_BOLD, TS_SMALL, tx, y, tw * 0.6f, ui->t->text, str(c->author));
            draw_line(ui, FONT_REGULAR, TS_SMALL, tx + used + UX(8), y, tw * 0.35f, ui->t->text3, fmt_published(ui, str(c->published)));
            draw_box(ui, FONT_REGULAR, TS_LABEL, (Rect){tx, y + nh, tw, UX(4000)}, ui->t->text, str(c->text), 12, true);
            if (c->likes > 0)
                draw_text(ui, FONT_REGULAR, TS_SMALL, tx, y + c->h - UX(16) - nh + UX(4), ui->t->text3,
                          str(arena_fmt(&ui->frame, "+%s", fmt_count(ui, c->likes).p)));
        }
        y += c->h;
    }
    if (k->t_comments || !k->comments_done) {
        for (int i = 0; i < 3; i++, y += UX(72)) {
            skeleton(ui, (Rect){x, y, d, d}, d / 2);
            skeleton(ui, (Rect){tx, y + UX(4), tw * 0.3f, UX(12)}, UX(6));
            skeleton(ui, (Rect){tx, y + UX(26), tw * 0.8f, UX(12)}, UX(6));
        }
    } else if (!k->n_comments) {
        y += draw_box(ui, FONT_REGULAR, TS_BODY, (Rect){x, y, w, UX(100)}, ui->t->text2, T(T_NO_COMMENTS), 2, true);
    } else if (k->comments_more) {
        float bw = button_w(ui, IC_DOWN, T(T_MORE_COMMENTS));
        if (button(ui, ID("more-comments"), (Rect){tx, y, bw, UX(40)}, IC_DOWN, T(T_MORE_COMMENTS), BTN_PLAIN, 0))
            watch_comments(ui);
        y += UX(40);
    }
    return y - top;
}

static float list(Ui *ui, u64 id, const Items *l, float x, float y, float w, int place)
{
    float top = y;
    for (int i = 0; i < l->n; i++) {
        Rect r = {x, y, w, 0};
        float h = card_list(ui, 0, r, l->v[i], place, false);
        if (y < 2 * ui->H && y + h > -ui->H)
            card_list(ui, id_at(id, (u64)i), r, l->v[i], place, true);
        y += h;
    }
    return y - top;
}

static float related(Ui *ui, float x, float y, float w)
{
    const Watch *k = &ui->w;
    float top = y;
    if (ui->store.queue.n) {
        y += heading(ui, x, y, T(T_QUEUE)) + UX(16);
        y += list(ui, ID("queue"), &ui->store.queue, x, y, w, CARD_QUEUE) + UX(20);
    }
    y += heading(ui, x, y, T(T_RELATED)) + UX(16);
    if (!k->related.n) {
        for (int i = 0; i < 5 && !k->related_done && !k->error; i++, y += UX(108)) {
            skeleton(ui, (Rect){x, y, w * 0.42f, UX(94)}, UX(10));
            skeleton(ui, (Rect){x + w * 0.45f, y + UX(8), w * 0.5f, UX(12)}, UX(6));
            skeleton(ui, (Rect){x + w * 0.45f, y + UX(30), w * 0.3f, UX(12)}, UX(6));
        }
        return y - top;
    }
    y += list(ui, ID("related"), &k->related, x, y, w, CARD_FEED);
    return y - top;
}

static float details(Ui *ui, float x, float y, float w)
{
    const Watch *k = &ui->w;
    float top = y;
    y += draw_box(ui, FONT_BOLD, ui->wide ? TS_TITLE : TS_HEAD, (Rect){x, y, w, UX(120)}, ui->t->text, k->video->v.title, 3, true) + UX(16);
    y += actions(ui, x, y, w) + UX(16);
    if (k->description)
        y += description(ui, x, y, w) + UX(28);
    else
        skeleton(ui, (Rect){x, y, w, UX(96)}, UX(RADIUS_CARD)), y += UX(124);
    return y - top;
}

// One tap to what is below a video, without scrolling past everything else.
static float sections(Ui *ui, Page *p, float x, float y, float w)
{
    static const TextId names[] = {T_UP_NEXT, T_COMMENTS, T_ABOUT};
    float top = y, cx = x;
    int group = ui->group;
    ui->group = GROUP_PAGE + 1;
    p->tab = CLAMP(p->tab, 0, 2);
    for (int i = 0; i < COUNT(names); i++)
        if (chip(ui, id_at(ID("section"), (u64)i), &cx, y, T(names[i]), p->tab == i, true)) {
            p->tab = i;
            ui_need(ui, 0);
        }
    ui->group = group;
    y += UX(56);
    if (p->tab == 1) {
        y += comments(ui, x, y, fminf(w, UX(900)), false);
    } else if (p->tab == 2) {
        y += ui->w.description ? description(ui, x, y, fminf(w, UX(900))) : 0;
    } else if (ui->tv && ui->w.related.n) {
        if (ui->store.queue.n) {
            y += heading(ui, x, y, T(T_QUEUE)) + UX(16);
            y += cards_grid(ui, ID("queue"), &ui->store.queue, x, y, w, CARD_QUEUE, false, NULL) + UX(16);
        }
        y += cards_grid(ui, ID("related"), &ui->w.related, x, y, w, CARD_FEED, false, NULL);
    } else {
        y += related(ui, x, y, w);
    }
    return y - top;
}

// On a TV the picture always fills the screen; the page slides over it.
static void tv_page(Ui *ui, Page *p)
{
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    float shade = CLAMP(off / (v.h * 0.7f), 0.f, 1.f);
    int from = ui->n_hits;
    player_draw(ui, v);
    for (int i = from; i < ui->n_hits && ui->focus; i++)
        if (ui->hits[i].id == ui->focus && p->scroll.target > 0)
            scroll_to(&p->scroll, 0), ui_need(ui, 0);
    if (shade > 0)
        gfx_rect(ui->g, v, 0, with_alpha(ui->t->bg, 0.94f * shade));
    float y = v.y + v.h + UX(24) - off, top = y;
    if (controls_up(ui) && !ui->w.error && !ui->w.next_at) {
        y += draw_box(ui, FONT_BOLD, TS_TITLE, (Rect){x, y, w, UX(120)}, ui->t->text, ui->w.video->v.title, 2, true) + UX(14);
        y += actions(ui, x, y, w) + UX(20);
        y += sections(ui, p, x, y, w);
        // Once the focus is in the text, the text gets most of the screen.
        for (int i = from; i < ui->n_hits; i++)
            if (ui->hits[i].id == ui->focus && ui->hits[i].group == GROUP_PAGE && p->scroll.target < v.h * 0.72f)
                scroll_to(&p->scroll, v.h * 0.72f), ui_need(ui, 0);
    } else {
        y += v.h;
    }
    area_end(ui, v.h + UX(24) + y - top + UX(48));
}

void watch_page(Ui *ui, Page *p)
{
    if (!ui->w.video) {
        message(ui, ui->view, IC_PLAY, T(T_ERR_UNAVAILABLE), T(T_ERR_UNAVAILABLE_TEXT), false);
        return;
    }
    if (ui->tv) {
        tv_page(ui, p);
        return;
    }
    Rect v = ui->view;
    if (ui->immersive) {
        player_draw(ui, v);
        return;
    }
    bool beside = v.w > UX(960);
    float pad = ui->pad, side = beside ? CLAMP(v.w * 0.27f, UX(330), UX(440)) : 0;
    if (!ui->wide) {   // the picture stays while the text scrolls below it
        float h = roundf(v.w * 9 / 16);
        player_draw(ui, (Rect){v.x, v.y, v.w, h});
        v.y += h;
        v.h -= h;
    }
    float off = area_begin(ui, &p->scroll, v, false), y = v.y - off + (ui->wide ? UX(8) : UX(16)), top = y;
    float x = v.x + pad, w = v.w - 2 * pad - (beside ? side + UX(32) : 0);
    if (ui->wide) {
        float h = fminf(roundf(w * 9 / 16), v.h - UX(120));
        float pw = fminf(w, roundf(h * 16 / 9));
        player_draw(ui, (Rect){x, y, beside ? w : pw, h});
        y += h + UX(20);
    }
    float left, right = top;
    if (beside) {
        left = y + details(ui, x, y, w);
        right += related(ui, x + w + UX(32), top, side);
        left += comments(ui, x, left, w, true);
    } else {
        left = y + draw_box(ui, FONT_BOLD, TS_HEAD, (Rect){x, y, w, UX(120)}, ui->t->text, ui->w.video->v.title, 3, true) + UX(14);
        left += actions(ui, x, left, w) + UX(18);
        left += sections(ui, p, x, left, w);
    }
    area_end(ui, fmaxf(left, right) - top + UX(56));
}
