// The queue: what was played, what plays, what waits. Rows are moved at their right end; below are big buttons.
#include <math.h>

#include "ui.h"

#define ROW 70

typedef enum { ROW_PLAYED, ROW_NOW, ROW_WAITS } RowKind;

static bool queue_row(Ui *ui, u64 id, Rect r, const Item *it, RowKind kind, float lift)
{
    float pw = UX(100), ph = roundf(pw * 9 / 16), pad = UX(7);
    float right = kind == ROW_WAITS ? UX(92) : UX(16);
    u32 st = lift > 0 ? 0 : hit(ui, id, (Rect){r.x, r.y, r.w - (kind == ROW_WAITS ? right : 0), r.h}, HIT_FOCUS | HIT_LONG);
    if (!visible(ui, r))
        return false;
    float up = lift > 0 ? 1 : anim(ui, id, kind == ROW_NOW ? 1 : st & (HOT | HELD) ? 0.7f : 0, 120);
    if (lift > 0)
        gfx_shadow(ui->g, r, UX(12), UX(18), ui->t->shadow);
    gfx_rect(ui->g, r, UX(12), with_alpha(ui->t->raised, up));
    card_picture(ui, (Rect){r.x + pad, r.y + (r.h - ph) / 2, pw, ph}, it, UX(8));
    float x = r.x + pad + pw + UX(12), w = r.x + r.w - right - x, sh = text_h(ui, FONT_REGULAR, TS_SMALL);
    Str title = it->v.title.n ? it->v.title : it->v.url;
    float th = draw_box(ui, FONT_BOLD, TS_LABEL, (Rect){x, 0, w, r.h}, 0, title, 2, false), y = r.y + (r.h - th - sh - UX(3)) / 2;
    Color c = kind == ROW_NOW ? ui->t->accent_text : kind == ROW_PLAYED ? ui->t->text2 : ui->t->text;
    draw_box(ui, FONT_BOLD, TS_LABEL, (Rect){x, y, w, r.h}, c, title, 2, true);
    draw_line(ui, FONT_REGULAR, TS_SMALL, x, y + th + UX(3), w, kind == ROW_PLAYED ? ui->t->text3 : ui->t->text2,
              kind == ROW_NOW ? T(T_NOW_PLAYING) : it->v.channel);
    if (st & MENU)
        menu_video(ui, it, kind == ROW_WAITS ? CARD_QUEUE : 0, ui->in.click_x, ui->in.click_y);
    return st & CLICKED;
}

// The rows that wait. One that is held at its end floats under the finger, the others make room.
static float waiting(Ui *ui, Page *p, Rect view, float x, float y, float w)
{
    Items *q = &ui->store.queue;
    float h = UX(ROW), step = h + UX(4);
    int from = ui->grabbed - 1, to = from;
    if (from >= q->n)
        ui->grabbed = 0, from = -1;
    float held_y = ui->in.y - ui->grab_y;
    if (from >= 0) {
        to = CLAMP((int)floorf((held_y + h / 2 - y) / step), 0, q->n - 1);
        float edge = UX(70), push = 0;   // near the edge the list goes on
        if (ui->in.y < view.y + edge)
            push = -(view.y + edge - ui->in.y);
        else if (ui->in.y > view.y + view.h - edge)
            push = ui->in.y - (view.y + view.h - edge);
        if (push != 0)
            scroll_to(&p->scroll, CLAMP(p->scroll.pos + push * ui->dt * 9, 0.f, p->scroll.max));
        ui_need(ui, 0);
    }
    int gone = -1, play = -1;
    bool still = false;
    for (int i = 0; i < q->n; i++) {
        int place = i == from ? to : from >= 0 && from < i && i <= to ? i - 1 : from >= 0 && to <= i && i < from ? i + 1 : i;
        // Only while one is moved: afterwards every row already stands where it belongs.
        float shift = from >= 0 ? anim(ui, id_at(ID("queue-shift"), (u64)i), (float)(place - i), 130) : 0;
        Rect r = {x, y + ((float)i + (i == from ? 0 : shift)) * step, w, h};
        float cy = r.y + h / 2;
        u32 grip = hit(ui, id_at(ID("queue-grip"), (u64)i), (Rect){x + w - UX(48), r.y, UX(48), h}, HIT_GRAB);
        if (grip & HELD) {
            still = true;
            if (!ui->grabbed) {
                ui->grabbed = i + 1;
                ui->grab_y = ui->in.y - r.y;
                buzz(ui, PIPE_HAPTIC_TICK);
            }
        }
        if (i == from)
            continue;
        if (queue_row(ui, id_at(ID("queue-row"), (u64)i), r, q->v[i], ROW_WAITS, 0))
            play = i;
        if (!visible(ui, r))
            continue;
        if (icon_button(ui, id_at(ID("queue-gone"), (u64)i), x + w - UX(68), cy, 40, IC_CLOSE, ui->t->text3, 0))
            gone = i;
        draw_icon(ui, IC_GRIP, x + w - UX(26), cy, UX(22), grip & HOT ? ui->t->text : ui->t->text2);
    }
    if (from >= 0) {
        Rect r = {x, CLAMP(held_y, view.y, view.y + view.h - h), w, h};
        queue_row(ui, 0, r, q->v[from], ROW_WAITS, 1);
        draw_icon(ui, IC_GRIP, x + w - UX(26), r.y + h / 2, UX(22), ui->t->accent_text);
        if (!still) {
            store_queue_move(&ui->store, from, to);
            ui->grabbed = 0;
            buzz(ui, PIPE_HAPTIC_TICK);
        }
    }
    float all = (float)q->n * step;
    if (gone >= 0)
        store_unqueue(&ui->store, item_key(&q->v[gone]->v));
    else if (play >= 0)
        queue_open(ui, play);
    return all;
}

static float tools(Ui *ui, float x, float y)
{
    Store *s = &ui->store;
    float h = UX(44), bw = button_w(ui, IC_SAVE, T(T_SAVE_TO));
    if (button(ui, ID("queue-keep"), (Rect){x, y, bw, h}, IC_SAVE, T(T_SAVE_TO), BTN_PLAIN, 0)) {
        int list = store_list_new(s, T(T_QUEUE));
        const Items *const from[] = {&s->played, &s->queue};
        for (int k = 0; list >= 0 && k < COUNT(from); k++)
            for (int i = 0; i < from[k]->n; i++)
                if (items_find(&s->lists[list].items, item_key(&from[k]->v[i]->v)) < 0)
                    store_list_toggle(s, list, from[k]->v[i]);
        if (list >= 0)
            ui_toast(ui, T_NOW_SAVED);
    }
    x += bw + UX(8);
    if (button(ui, ID("queue-clear"), (Rect){x, y, button_w(ui, IC_TRASH, T(T_CLEAR)), h}, IC_TRASH, T(T_CLEAR), BTN_PLAIN, 0)) {
        items_clear(&s->queue);
        items_clear(&s->played);
        store_changed(s);
    }
    return h + UX(16);
}

static void buttons(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    const Theme *t = ui->t;
    int repeat = ui->store.set.repeat;
    float x, width = r.w - 2 * ui->pad, cy = r.y + UX(28);
    gfx_rect(ui->g, r, 0, t->surface);
    i64 all = w->ps.duration_us > 0 ? w->ps.duration_us : MAX(w->video->v.duration_s, 0) * 1000000;
    Str now = fmt_time(ui, watch_position(ui) / 1000000), end = w->ps.live ? T(T_LIVE) : fmt_time(ui, all / 1000000);
    float tw = fmaxf(text_w(ui, FONT_BOLD, TS_SMALL, now), text_w(ui, FONT_BOLD, TS_SMALL, end)) + UX(12), ty = cy - text_h(ui, FONT_BOLD, TS_SMALL) / 2;
    plain_begin(ui, &r);   // time runs from left to right everywhere
    x = r.x + ui->pad;
    draw_text(ui, FONT_BOLD, TS_SMALL, x, ty, t->text2, now);
    draw_text_right(ui, FONT_BOLD, TS_SMALL, x + width, ty, t->text2, end);
    if (!w->ps.live)
        scrub_bar(ui, x + tw, cy, width - 2 * tw, t->text);
    float cx = x + width / 2, by = r.y + UX(88), gap = fminf(UX(58), width / 7);
    bool stopped = w->paused || w->ps.status == PIPE_PLAYER_ENDED;
    gfx_rect(ui->g, (Rect){cx - UX(30), by - UX(30), UX(60), UX(60)}, UX(30), t->accent);
    if (icon_button(ui, ID("queue-play"), cx, by, 60, stopped ? IC_PLAY : IC_PAUSE, t->on_accent, HIT_FIRST))
        watch_pause(ui, !stopped);
    if (icon_button(ui, ID("queue-back"), cx - gap * 1.15f, by, 48, IC_REWIND, t->text, 0))
        watch_jump(ui, -10);
    if (icon_button(ui, ID("queue-on"), cx + gap * 1.15f, by, 48, IC_FORWARD, t->text, 0))
        watch_jump(ui, 10);
    if (icon_button(ui, ID("queue-prev"), cx - gap * 2.1f, by, 48, IC_PREV, t->text, 0))
        watch_prev(ui);
    else if (watch_next(ui) && icon_button(ui, ID("queue-next"), cx + gap * 2.1f, by, 48, IC_NEXT, t->text, 0))
        watch_play_next(ui);
    if (icon_button(ui, ID("queue-repeat"), cx - gap * 3.02f, by, 48, repeat == REPEAT_ONE ? IC_REPEAT_ONE : IC_REPEAT,
                    repeat ? t->accent_text : t->text3, 0))
        queue_repeat(ui);
    if (icon_button(ui, ID("queue-mix"), cx + gap * 3.02f, by, 48, IC_SHUFFLE, ui->store.queue.n > 1 ? t->text : t->text3, 0))
        queue_shuffle(ui);
    if (ui->tv)   // elsewhere it is in the header
        sound_button(ui, ID("queue-sound"), x + width, by, t->text);
    plain_end(ui);
}

void queue_page(Ui *ui, Page *p)
{
    Store *s = &ui->store;
    Rect v = ui->view;
    float end = v.y + v.h, low = ui->w.video ? UX(132) : 0;
    if (ui->w.video && !ui->wide)
        end = fminf(end, mini_bar(ui).y - UX(4));
    Rect view = {v.x, v.y, v.w, fmaxf(end - low - v.y, UX(80))};
    float w = fminf(v.w - 2 * ui->pad, UX(720)), x = v.x + ui->pad, step = UX(ROW + 4);
    float off = area_begin(ui, &p->scroll, view, false), top = view.y + UX(4) - off, y = top;
    int back = -1;
    if (s->played.n) {
        draw_text(ui, FONT_BOLD, TS_SMALL, x, y, ui->t->text2, T(T_PLAYED));
        y += UX(26);
        for (int i = s->played.n - 1; i >= 0; i--, y += step)
            if (queue_row(ui, id_at(ID("played-row"), (u64)i), (Rect){x, y, w, UX(ROW)}, s->played.v[i], ROW_PLAYED, 0))
                back = i;
        y += UX(8);
    }
    if (!p->asked) {   // it opens at what plays, not at the oldest
        p->asked = true;
        p->scroll.pos = p->scroll.target = fmaxf(0, y - top - UX(ROW));
        ui_need(ui, 0);
    }
    if (ui->w.video) {
        queue_row(ui, ID("now-row"), (Rect){x, y, w, UX(ROW)}, ui->w.video, ROW_NOW, 0);
        y += step + UX(4);
    }
    y += waiting(ui, p, view, x, y, w) + UX(8);
    if (s->queue.n || s->played.n) {
        y += tools(ui, x, y);
    } else {
        message(ui, (Rect){x, y, w, UX(200)}, IC_QUEUE, T(T_EMPTY_QUEUE), T(T_EMPTY_QUEUE_TEXT), false);
        y += UX(200);
    }
    const Items *l = &ui->w.related;
    if (l->n) {
        y += heading(ui, x, y, T(T_RELATED)) + UX(14);
        for (int i = 0; i < l->n; i++) {
            Rect r = {x, y, w - UX(48), 0};
            float h = card_list(ui, 0, r, l->v[i], CARD_FEED, false);
            card_list(ui, id_at(ID("queue-related"), (u64)i), r, l->v[i], CARD_FEED, true);
            if (icon_button(ui, id_at(ID("queue-add"), (u64)i), x + w - UX(22), y + h / 2 - UX(6), 44, IC_PLUS, ui->t->text2, 0)) {
                store_queue(s, l->v[i], false);
                ui_toast(ui, T_QUEUED);
            }
            y += h;
        }
    }
    area_end(ui, y - top + UX(24));
    if (ui->w.video)
        buttons(ui, (Rect){v.x, view.y + view.h, ui->wide ? w + 2 * ui->pad : v.w, low});
    if (back >= 0)
        queue_back(ui, back);
}
