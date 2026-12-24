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
        Str label = str(arena_fmt(&ui->frame, "%s \"%.*s\"", ui_text(T_SEARCH_FOR), (int)typed.n, typed.p));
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

// Letters for a remote. The system keyboard is one key away for every other script.
float tv_keyboard(Ui *ui, float x, float y)
{
    static const char keys[] = "abcdefghijklmnopqrstuvwxyz1234567890";
    enum { COLS = 6 };
    float k = UX(44), gap = UX(6), w = COLS * (k + gap) - gap;
    int group = ui->group;
    ui->group = GROUP_PAGE + 2;
    Rect box = {x, y, w, UX(48)};
    gfx_rect(ui->g, box, UX(12), ui->t->surface);
    field_draw(ui, inset(box, UX(14), 0), TS_BODY);
    y += UX(48 + 14);
    for (int i = 0; keys[i]; i++) {
        Rect r = {x + (float)(i % COLS) * (k + gap), y + (float)(i / COLS) * (k + gap), k, k};
        u32 st = hit(ui, id_at(ID("letter"), (u64)i), r, HIT_FOCUS | (i ? 0 : HIT_FIRST | HIT_ENTRY));
        gfx_rect(ui->g, r, UX(10), st & (HOT | FOCUSED) ? ui->t->hover : ui->t->raised);
        draw_text_mid(ui, FONT_BOLD, TS_HEAD, r, ui->t->text, (Str){keys + i, 1});
        if (st & CLICKED)
            field_insert(&ui->field, (Str){keys + i, 1});
    }
    y += 6 * (k + gap) + UX(4);
    float bw = (w - 3 * gap) / 4;
    static const Icon icons[] = {IC_KEYBOARD, IC_BACKSPACE, IC_TRASH, IC_SEARCH};
    for (int i = 0; i < 4; i++) {
        Rect r = {x + (float)i * (bw + gap), y, bw, UX(44)};
        if (!button(ui, id_at(ID("key"), (u64)i), r, icons[i], (Str){0}, i == 3 ? BTN_FILLED : BTN_PLAIN, 0))
            continue;
        PipeEvent back = {.type = PIPE_EV_KEY_DOWN, .key = PIPE_KEY_BACKSPACE};
        switch (i) {
        case 0: field_activate(ui, true); break;
        case 1: field_key(ui, &back); break;
        case 2: field_set(&ui->field, S("")); break;
        default: do_search(ui, str(ui->field.text)); break;
        }
    }
    y += UX(44 + 6);
    if (button(ui, ID("key-space"), (Rect){x, y, w, UX(40)}, -1, T(T_KEY_SPACE), BTN_PLAIN, 0))
        field_insert(&ui->field, S(" "));
    ui->group = group;
    return w;
}

void search_page(Ui *ui, Page *p)
{
    if (ui->tv) {
        float used = tv_keyboard(ui, ui->view.x + ui->pad, ui->view.y + UX(36)) + UX(32) + ui->pad;
        ui->view.x += used;
        ui->view.w -= used;
        ui->pad = UX(8);
    }
    Rect v = ui->view;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 36 : 16) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    bool typing = strcmp(ui->field.text, p->query) != 0 && (ui->field.active || ui->tv);
    if (!p->query[0] || typing) {
        float sw = fminf(w, UX(640));
        y += suggestions(ui, ui->tv ? x : x + (w - sw) / 2, y, sw);
    } else {
        bool reached = false;
        if (!p->asked)
            page_ask(ui, p);
        if (p->items.n) {
            y += cards_grid(ui, ID("results"), &p->items, x, y, w, 0, p->more && !p->error, &reached);
            if (reached)
                page_ask(ui, p);
        } else if (p->error) {
            if (failure(ui, (Rect){x, y, w, v.h * 0.8f}, p->error, p->message))
                page_retry(ui, p);
        } else if (!p->asked || p->ticket) {
            y += placeholder_grid(ui, x, y, w, 3);
        } else {
            message(ui, (Rect){x, y, w, v.h * 0.8f}, IC_SEARCH, T(T_NO_RESULTS), T(T_NO_RESULTS_TEXT), false);
        }
    }
    area_end(ui, y - top + UX(48));
}
