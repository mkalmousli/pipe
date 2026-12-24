#include <math.h>

#include "ui.h"

static bool searched(const Store *s, Str text)
{
    for (int i = 0; i < s->n_searches; i++)
        if (str_eq(str(s->searches[i]), text))
            return true;
    return false;
}

static bool row(Ui *ui, u64 id, Rect r, Icon ic, Str s, bool *second, Icon what)
{
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_QUIET);
    float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 100), cy = r.y + r.h / 2;
    if (up > 0)
        gfx_rect(ui->g, r, UX(10), with_alpha(ui->t->raised, up));
    draw_icon(ui, ic, r.x + UX(22), cy, UX(20), ui->t->text2);
    draw_line(ui, FONT_REGULAR, TS_BODY, r.x + UX(48), cy - text_h(ui, FONT_REGULAR, TS_BODY) / 2, r.w - UX(100), ui->t->text, s);
    if (second && icon_button(ui, id_at(id, 3), r.x + r.w - UX(24), cy, 36, what, ui->t->text3, HIT_QUIET))
        *second = true;
    return st & CLICKED;
}

// Without a letter typed: channels that were watched, then the topics of the home page.
static float ideas(Ui *ui, float x, float y, float w)
{
    const Store *s = &ui->store;
    Str list[10];
    int n = 0;
    for (int i = 0; i < s->subs.n && n < 3; i++)
        list[n++] = s->subs.v[i]->v.title;
    for (int i = 0; i < s->history.n && n < 6; i++) {
        Str name = s->history.v[i]->v.channel;
        bool known = !name.n || store_hidden(s, &s->history.v[i]->v);
        for (int k = 0; k < n; k++)
            known |= str_eq(list[k], name);
        if (!known)
            list[n++] = name;
    }
    for (int i = 0; i < UI_TOPICS && n < COUNT(list); i++)
        if (s->topics & (1u << i))
            list[n++] = topic_name(ui->lang, i);
    if (!n)
        return 0;
    float top = y, h = UX(48);
    y += UX(16);
    y += heading(ui, x, y, T(T_FOR_YOU)) + UX(8);
    for (int i = 0; i < n; i++, y += h)
        if (row(ui, id_at(ID("idea"), (u64)i), (Rect){x, y, w, h}, IC_SEARCH, list[i], NULL, IC_CLOSE))
            do_search(ui, list[i]);
    return y - top;
}

static float suggestions(Ui *ui, float x, float y, float w)
{
    const Store *s = &ui->store;
    float top = y, h = UX(48);
    Str typed = str_trim(str(ui->field.text));
    if (looks_like_link(typed)) {
        if (row(ui, ID("link"), (Rect){x, y, w, h}, IC_LINK, T(T_OPEN_LINK), NULL, IC_CLOSE))
            open_link(ui, typed);
        y += h;
    } else if (typed.n) {
        Str label = fmt_fill(ui, T(T_SEARCH_FOR), typed);
        if (row(ui, ID("go"), (Rect){x, y, w, h}, IC_SEARCH, label, NULL, IC_CLOSE))
            do_search(ui, typed);
        y += h;
    }
    int shown = 0, removed = -1;
    Str offers[MAX_OFFERS];
    int n = typed.n && !looks_like_link(typed) ? complete(ui, str(ui->field.text), NULL, offers) : 0;
    for (int i = 0; i < n; i++) {
        bool take = false;
        if (str_eq(offers[i], typed))
            continue;
        if (row(ui, id_at(ID("offer"), (u64)i), (Rect){x, y, w, h}, searched(s, offers[i]) ? IC_CLOCK : IC_SEARCH, offers[i], &take, IC_UP))
            do_search(ui, offers[i]);
        if (take) {   // into the box, to go on from there
            field_set(&ui->field, offers[i]);
            field_insert(&ui->field, S(" "));
            ui_need(ui, 0);
        }
        y += h;
    }
    for (int i = 0; i < s->n_searches && shown < 8 && !typed.n; i++) {
        if (!shown++ && !typed.n)
            y += heading(ui, x, y, T(T_RECENT_SEARCHES)) + UX(8);
        bool gone = false;
        if (row(ui, id_at(ID("recent"), (u64)i), (Rect){x, y, w, h}, IC_CLOCK, str(s->searches[i]), &gone, IC_CLOSE))
            do_search(ui, str(s->searches[i]));
        if (gone)
            removed = i;
        y += h;
    }
    if (removed >= 0)
        store_search_remove(&ui->store, removed);
    if (!typed.n)
        y += ideas(ui, x, y, w);
    if (y == top && !typed.n)
        message(ui, (Rect){x, y, w, UX(320)}, IC_SEARCH, T(T_SEARCH_START), T(T_SEARCH_START_TEXT), false);
    return y - top;
}

static void results(Ui *ui, Page *p, float x, float *y, float w)
{
    Rect v = ui->view;
    bool reached = false;
    float cx = x;
    int group = ui->group;
    ui->group = GROUP_PAGE + 3;
    if (chip(ui, ID("find-videos"), &cx, *y, T(T_VIDEOS), !p->tab, true) && p->tab)
        search_kind(ui, p, false);
    if (chip(ui, ID("find-songs"), &cx, *y, T(T_SONGS), p->tab, true) && !p->tab)
        search_kind(ui, p, true);
    ui->group = group;
    *y += UX(56);
    if (!p->asked)
        page_ask(ui, p);
    if (ui->to_results && p->asked && !p->ticket) {
        ui->to_results = false;
        if (p->items.n)
            focus_set(ui, id_at(ID("results"), 0));
    }
    if (p->items.n) {
        *y += cards_grid(ui, ID("results"), &p->items, x, *y, w, 0, p->more && !p->error, &reached);
        if (reached && !p->live)
            page_ask(ui, p);
    } else if (p->error) {
        if (failure(ui, (Rect){x, *y, w, v.h * 0.8f}, p->error, p->message, &p->retry))
            page_retry(ui, p);
    } else if (!p->asked || p->ticket) {
        *y += placeholder_grid(ui, x, *y, w, 3);
    } else {
        message(ui, (Rect){x, *y, w, v.h * 0.8f}, IC_SEARCH, T(T_NO_RESULTS), T(T_NO_RESULTS_TEXT), false);
    }
}

// Beside the letters: what might be meant, and below it what that finds.
static float offers_list(Ui *ui, const Str *offers, int n, float x, float y, float w)
{
    float top = y, h = UX(44);
    Str words = str_trim(str(ui->field.text));
    int group = ui->group;
    ui->group = GROUP_SUGGEST;
    if (looks_like_link(words)) {
        if (row(ui, ID("link"), (Rect){x, y, w, h}, IC_LINK, T(T_OPEN_LINK), NULL, IC_CLOSE))
            open_link(ui, words);
        y += h;
    }
    for (int i = 0; i < n; i++, y += h)
        if (row(ui, id_at(ID("offer"), (u64)i), (Rect){x, y, w, h}, IC_SEARCH, offers[i], NULL, IC_CLOSE))
            do_search(ui, offers[i]);
    ui->group = group;
    return y > top ? y - top + UX(16) : 0;
}

// Looks the text up once nothing was typed for a moment. The pause is long enough not to ask for every letter.
static void look_ahead(Ui *ui, Page *p, Str guess)
{
    const u64 pause = UINT64_C(900000000);
    if (!ui->typed_at)
        return;
    u64 waited = ui->now - ui->typed_at;
    if (waited < pause) {
        ui_need(ui, pause - waited);
        return;
    }
    ui->typed_at = 0;
    Str words = str_trim(str(ui->field.text));
    if (words.n >= 3 && guess.n > words.n && ui->field.text[ui->field.len - 1] != ' ')
        words = guess;   // the last word is not finished: show what it will probably become
    if (words.n >= 3 && !looks_like_link(words) && !str_eq(words, str(p->query)))
        live_search(ui, p, words);
}

static void tv_search(Ui *ui, Page *p)
{
    Str offers[MAX_OFFERS], words = str_trim(str(ui->field.text));
    bool finished = p->query[0] && !p->live && str_eq(words, str(p->query));
    int n = finished ? 0 : complete(ui, str(ui->field.text), &p->items, offers);
    look_ahead(ui, p, ui->suggest.n && n ? offers[0] : S(""));
    float used = tv_keyboard(ui, ui->view.x + ui->pad, ui->view.y + UX(36), offers, n) + UX(32) + ui->pad;
    ui->view.x += used;
    ui->view.w -= used;
    ui->pad = UX(8);
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(36) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    if (!words.n) {
        y += suggestions(ui, x, y, fminf(w, UX(640)));
    } else {
        if (!finished)
            y += offers_list(ui, offers, p->query[0] ? MIN(n, 4) : n, x, y, fminf(w, UX(640)));
        if (p->query[0]) {
            if (p->live && !str_eq(words, str(p->query)))
                y += heading(ui, x, y, str(p->query)) + UX(14);
            results(ui, p, x, &y, w);
        }
    }
    area_end(ui, y - top + UX(48));
}

void search_page(Ui *ui, Page *p)
{
    if (ui->tv) {
        tv_search(ui, p);
        return;
    }
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    bool typing = strcmp(ui->field.text, p->query) != 0 && ui->field.active;
    if (!p->query[0] || typing) {
        float sw = fminf(w, UX(640));
        y += suggestions(ui, x + (w - sw) / 2, y, sw);
    } else {
        results(ui, p, x, &y, w);
    }
    area_end(ui, y - top + UX(48));
}
