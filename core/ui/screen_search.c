#include <math.h>
#include <strings.h>

#include "ui.h"

static bool contains(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; n && *hay; hay++)
        if (!strncasecmp(hay, needle, n))
            return true;
    return !n;
}

static bool row(Ui *ui, u64 id, Rect r, Icon ic, Str s, bool *removed)
{
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_QUIET);
    float up = anim(ui, id, st & (HOT | HELD) ? 1 : 0, 100), cy = r.y + r.h / 2;
    if (up > 0)
        gfx_rect(ui->g, r, UX(10), with_alpha(ui->t->raised, up));
    draw_icon(ui, ic, r.x + UX(22), cy, UX(20), ui->t->text2);
    draw_line(ui, FONT_REGULAR, TS_BODY, r.x + UX(48), cy - text_h(ui, FONT_REGULAR, TS_BODY) / 2, r.w - UX(100), ui->t->text, s);
    if (removed && icon_button(ui, id_at(id, 3), r.x + r.w - UX(24), cy, 36, IC_CLOSE, ui->t->text3, HIT_QUIET))
        *removed = true;
    return st & CLICKED;
}

static float suggestions(Ui *ui, float x, float y, float w)
{
    const Store *s = &ui->store;
    float top = y, h = UX(48);
    Str typed = str_trim(str(ui->field.text));
    if (looks_like_link(typed)) {
        if (row(ui, ID("link"), (Rect){x, y, w, h}, IC_LINK, T(T_OPEN_LINK), NULL))
            open_link(ui, typed);
        y += h;
    } else if (typed.n) {
        Str label = fmt_fill(ui, T(T_SEARCH_FOR), typed);
        if (row(ui, ID("go"), (Rect){x, y, w, h}, IC_SEARCH, label, NULL))
            do_search(ui, typed);
        y += h;
    }
    int shown = 0, removed = -1;
    for (int i = 0; i < s->n_searches && shown < 12; i++) {
        if (!contains(s->searches[i], ui->field.text))
            continue;
        if (!shown++ && !typed.n)
            y += heading(ui, x, y, T(T_RECENT_SEARCHES)) + UX(8);
        bool gone = false;
        if (row(ui, id_at(ID("recent"), (u64)i), (Rect){x, y, w, h}, IC_CLOCK, str(s->searches[i]), &gone))
            do_search(ui, str(s->searches[i]));
        if (gone)
            removed = i;
        y += h;
    }
    if (removed >= 0)
        store_search_remove(&ui->store, removed);
    if (y == top && !typed.n)
        message(ui, (Rect){x, y, w, UX(320)}, IC_SEARCH, T(T_SEARCH_START), T(T_SEARCH_START_TEXT), false);
    return y - top;
}

static void results(Ui *ui, Page *p, float x, float *y, float w)
{
    Rect v = ui->view;
    bool reached = false;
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
        if (failure(ui, (Rect){x, *y, w, v.h * 0.8f}, p->error, p->message))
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
        if (row(ui, ID("link"), (Rect){x, y, w, h}, IC_LINK, T(T_OPEN_LINK), NULL))
            open_link(ui, words);
        y += h;
    }
    for (int i = 0; i < n; i++, y += h)
        if (row(ui, id_at(ID("offer"), (u64)i), (Rect){x, y, w, h}, IC_SEARCH, offers[i], NULL))
            do_search(ui, offers[i]);
    ui->group = group;
    return y > top ? y - top + UX(16) : 0;
}

// Looks the text up once nothing was typed for a moment. The pause is long enough not to ask for every letter.
static void look_ahead(Ui *ui, Page *p)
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
    if (words.n >= 3 && !looks_like_link(words) && !str_eq(words, str(p->query)))
        live_search(ui, p, words);
}

static void tv_search(Ui *ui, Page *p)
{
    look_ahead(ui, p);
    Str offers[MAX_OFFERS], words = str_trim(str(ui->field.text));
    bool finished = p->query[0] && !p->live && str_eq(words, str(p->query));
    int n = finished ? 0 : complete(ui, str(ui->field.text), &p->items, offers);
    float used = tv_keyboard(ui, ui->view.x + ui->pad, ui->view.y + UX(36), n ? offers[0] : S("")) + UX(32) + ui->pad;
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
            y += offers_list(ui, offers, p->query[0] ? MIN(n, 3) : n, x, y, fminf(w, UX(640)));
        if (p->query[0])
            results(ui, p, x, &y, w);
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
