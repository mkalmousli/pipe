// The search box as an editor: UTF-8, selection, clipboard. One line, at most 511 bytes.
#include <math.h>

#include "ui.h"

void field_set(Field *f, Str s)
{
    f->len = f->cursor = f->anchor = 0;
    f->shift = 0;
    field_insert(f, s);
}

static int back(const Field *f, int i)
{
    if (i > 0)
        i--;
    while (i > 0 && ((u8)f->text[i] & 0xc0) == 0x80)
        i--;
    return i;
}

static int ahead(const Field *f, int i)
{
    if (i < f->len)
        i++;
    while (i < f->len && ((u8)f->text[i] & 0xc0) == 0x80)
        i++;
    return i;
}

static int word(const Field *f, int i, int dir)
{
    if (dir < 0) {
        while (i > 0 && f->text[i - 1] == ' ')
            i--;
        while (i > 0 && f->text[i - 1] != ' ')
            i--;
    } else {
        while (i < f->len && f->text[i] == ' ')
            i++;
        while (i < f->len && f->text[i] != ' ')
            i++;
    }
    return i;
}

static void drop(Field *f, int from, int to)
{
    memmove(f->text + from, f->text + to, (size_t)(f->len - to));
    f->len -= to - from;
    f->text[f->len] = 0;
    f->cursor = f->anchor = from;
}

static bool selection(const Field *f, int *from, int *to)
{
    *from = MIN(f->cursor, f->anchor);
    *to = MAX(f->cursor, f->anchor);
    return *from != *to;
}

void field_insert(Field *f, Str s)
{
    int from, to;
    if (selection(f, &from, &to))
        drop(f, from, to);
    const char *p = s.p, *end = s.n ? s.p + s.n : s.p;
    while (p < end) {
        char out[4];
        u32 cp = utf8_next(&p, end);
        if (cp == '\n' || cp == '\r' || cp == '\t')
            cp = ' ';
        if (cp < 32 || cp == 127)
            continue;
        int n = utf8_put(out, cp);
        if (f->len + n >= (int)sizeof f->text)
            break;
        memmove(f->text + f->cursor + n, f->text + f->cursor, (size_t)(f->len - f->cursor));
        memcpy(f->text + f->cursor, out, (size_t)n);
        f->len += n;
        f->cursor += n;
    }
    f->text[f->len] = 0;
    f->anchor = f->cursor;
}

void field_activate(Ui *ui, bool on)
{
    Field *f = &ui->field;
    if (f->active == on)
        return;
    f->active = on;
    f->anchor = on ? 0 : f->cursor;
    f->cursor = f->len;
    if (!on)
        f->anchor = f->cursor;
    ui->host->text_input(ui->host, on, ui->mirror ? ui->W - f->box.x - f->box.w : f->box.x, f->box.y, f->box.w, f->box.h);
}

static void copy(Ui *ui, int from, int to)
{
    char text[sizeof ui->field.text];
    memcpy(text, ui->field.text + from, (size_t)(to - from));
    text[to - from] = 0;
    ui->host->set_clipboard(ui->host, text);
}

// The text runs the other way than the interface.
static bool against(const Ui *ui)
{
    return gfx_text_rtl(str(ui->field.text)) != ui->mirror;
}

bool field_key(Ui *ui, const PipeEvent *e)
{
    Field *f = &ui->field;
    bool ctrl = e->mods & (PIPE_MOD_CTRL | PIPE_MOD_META), shift = e->mods & PIPE_MOD_SHIFT;
    int from, to;
    bool selected = selection(f, &from, &to);
    int at = f->cursor;
    switch (e->key) {
    case PIPE_KEY_ENTER:
        if (ui->tv || !ui->in.keys || !ui->focus) {
            Str words = str(f->text);
            field_activate(ui, false);
            do_search(ui, words);
            return true;
        }
        return false;
    case PIPE_KEY_ESCAPE:
    case PIPE_KEY_BACK:
        field_activate(ui, false);
        return true;
    case PIPE_KEY_BACKSPACE:
    case PIPE_KEY_DELETE:
        if (!selected) {
            int other = e->key == PIPE_KEY_DELETE ? (ctrl ? word(f, at, 1) : ahead(f, at))
                                                  : (ctrl ? word(f, at, -1) : back(f, at));
            from = MIN(at, other);
            to = MAX(at, other);
        }
        drop(f, from, to);
        return true;
    case PIPE_KEY_LEFT:
    case PIPE_KEY_RIGHT:
        if ((e->key == PIPE_KEY_LEFT) == against(ui))
            at = selected && !shift ? to : ctrl ? word(f, at, 1) : ahead(f, at);
        else
            at = selected && !shift ? from : ctrl ? word(f, at, -1) : back(f, at);
        break;
    case PIPE_KEY_HOME: at = 0; break;
    case PIPE_KEY_END: at = f->len; break;
    case PIPE_KEY_UP:
    case PIPE_KEY_DOWN:
    case PIPE_KEY_TAB:   // on to the suggestions; typing still goes into the box
        return false;
    default:
        if (ctrl && e->key == 'a') {
            f->anchor = 0;
            f->cursor = f->len;
        } else if (ctrl && (e->key == 'c' || e->key == 'x')) {
            if (selected)
                copy(ui, from, to);
            if (selected && e->key == 'x')
                drop(f, from, to);
        } else if (ctrl && e->key == 'v') {
            field_insert(f, str(ui->host->get_clipboard(ui->host)));
        } else if (e->key >= 32 && e->key < 256 && !ctrl) {
            ui->in.keys = ui->tv;   // letters arrive as TEXT
        } else {
            return false;
        }
        return true;
    }
    f->cursor = at;
    if (!shift)
        f->anchor = at;
    ui->in.keys = ui->tv;
    return true;
}

static float x_of(Ui *ui, const Field *f, float size, int i)
{
    float x = i ? text_w(ui, FONT_REGULAR, size, (Str){f->text, (size_t)i}) : 0;
    return against(ui) ? text_w(ui, FONT_REGULAR, size, str(f->text)) - x : x;
}

void field_draw(Ui *ui, Rect r, float size)
{
    Field *f = &ui->field;
    f->box = r;
    f->size = size;
    float h = text_h(ui, FONT_REGULAR, size), y = r.y + (r.h - h) / 2;
    if (f->active && ui->in.down && ui->in.press == ID("search-box") && ui->in.x >= 0) {
        // The pointer places the cursor and pulls a selection.
        int at = 0;
        float to = ui->in.x - r.x + f->shift, near = fabsf(x_of(ui, f, size, 0) - to);
        for (int i = 0; i < f->len;) {
            i = ahead(f, i);
            float d = fabsf(x_of(ui, f, size, i) - to);
            if (d < near) {
                near = d;
                at = i;
            }
        }
        if (ui->in.moved)
            f->cursor = at;
        else if (ui->now == ui->in.down_at)
            f->cursor = f->anchor = at;
    }
    float caret = x_of(ui, f, size, f->cursor);
    f->shift = f->active ? CLAMP(f->shift, caret - r.w + UX(4), caret) : 0;
    f->shift = fmaxf(f->shift, 0);
    clip_push(ui, (Rect){r.x - UX(1), r.y, r.w + UX(2), r.h});
    int from, to;
    if (f->active && selection(f, &from, &to)) {
        float a = x_of(ui, f, size, from), b = x_of(ui, f, size, to);
        gfx_rect(ui->g, (Rect){r.x - f->shift + fminf(a, b), y, fabsf(b - a), h}, UX(3), with_alpha(ui->t->accent, 0.35f));
    }
    if (f->len)
        draw_text(ui, FONT_REGULAR, size, r.x - f->shift, y, ui->t->text, str(f->text));
    else
        draw_line(ui, FONT_REGULAR, size, r.x, y, r.w, ui->t->text3, T(T_SEARCH_HINT));
    if (f->active)
        gfx_rect(ui->g, (Rect){roundf(r.x - f->shift + caret), y, fmaxf(1, roundf(UX(2))), h}, 0, ui->t->accent);
    clip_pop(ui);
}
