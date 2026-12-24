// Letters for a remote. What keeps the number of presses low:
//   - the block is a ring: beyond an edge comes the other side, so no letter is far away
//   - above the letters are those that will probably follow; after one of them the focus is on the next guess already
//   - OK held on any key takes the best suggestion, a word at a time
//   - results appear by themselves after a short pause, there is no need to walk to the search key
//   - remotes with media keys have delete, space and search under rewind, forward and play
#include <math.h>
#include <string.h>

#include "ui.h"

enum { COLS = 6 };
#define LATIN "abcdefghijklmnopqrstuvwxyz"

static const char *letters(int lang)
{
    static const struct { const char *code, *keys; } sets[] = {
        {"en", LATIN "'-.&"}, {"de", LATIN "äöüß"}, {"es", LATIN "ñáéó"}, {"fr", LATIN "éèàç"}, {"pt", LATIN "ãçáé"},
        {"tr", LATIN "çğıöşü"}, {"ru", "абвгдеёжзийклмнопрстуфхцчшщъыьэюя"},
        {"ar", "ابتثجحخدذرزسشصضطظعغفقكلمنهويةىءأإآئؤ"}};
    for (int i = 0; i < COUNT(sets); i++)
        if (!strcmp(sets[i].code, lang_code(lang)))
            return sets[i].keys;
    return sets[0].keys;
}

static void typed(Ui *ui)
{
    ui->typed_at = ui->now;
    ui->to_results = false;
    ui_need(ui, 0);
}

static void put(Ui *ui, Str s)
{
    field_insert(&ui->field, s);
    typed(ui);
}

static void erase(Ui *ui)
{
    PipeEvent back = {.type = PIPE_EV_KEY_DOWN, .key = PIPE_KEY_BACKSPACE};
    field_key(ui, &back);
    typed(ui);
}

// The space at the end is an invitation to go on with the next word.
static void take(Ui *ui, Str offer)
{
    if (!offer.n)
        return;
    field_set(&ui->field, offer);
    field_insert(&ui->field, S(" "));
    typed(ui);
}

static u32 key(Ui *ui, u64 id, Rect r, u32 flags, Str offer)
{
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_LONG | flags | (ui->key_last == id ? HIT_ENTRY : 0));
    if (ui->focus == id)
        ui->key_last = id;
    if (st & MENU)
        take(ui, offer);
    return st;
}

static bool wide_key(Ui *ui, const char *name, Rect r, int icon, Str label, bool strong, Str offer)
{
    u64 id = id_of(name, strlen(name));
    u32 st = key(ui, id, r, 0, offer);
    const Theme *t = ui->t;
    gfx_rect(ui->g, r, UX(10), strong ? t->accent : st & (HOT | FOCUSED) ? t->hover : t->raised);
    Color c = strong ? t->on_accent : t->text;
    if (icon >= 0)
        draw_icon(ui, (Icon)icon, r.x + r.w / 2, r.y + r.h / 2, UX(20), c);
    else
        draw_text_mid(ui, FONT_BOLD, TS_LABEL, r, c, label);
    return st & CLICKED;
}

// The place is always there, so that the letters below never move.
static void likely(Ui *ui, float x, float y, float kw, float k, float gap, const Str *offers, int n)
{
    Str next[NEXT_LETTERS];
    int count = next_letters(ui, str(ui->field.text), offers, n, next);
    bool here = false;
    for (int i = 0; i < NEXT_LETTERS; i++) {
        u64 id = id_at(ID("likely"), (u64)i);
        Rect r = {x + (float)i * (kw + gap), y, kw, k};
        here |= ui->focus == id;
        if (i >= count) {
            gfx_rect(ui->g, r, UX(10), with_alpha(ui->t->raised, 0.35f));
            continue;
        }
        u32 st = key(ui, id, r, 0, offers[0]);
        gfx_rect(ui->g, r, UX(10), with_alpha(ui->t->accent, st & (HOT | FOCUSED) ? 0.4f : 0.2f));
        if (next[i].p[0] == ' ')
            gfx_rect(ui->g, (Rect){r.x + kw * 0.28f, r.y + k * 0.62f, kw * 0.44f, UX(3)}, UX(1.5f), ui->t->accent_text);
        else
            draw_text_mid(ui, FONT_BOLD, TS_HEAD, r, ui->t->accent_text, next[i]);
        if (st & CLICKED) {
            put(ui, next[i]);
            focus_set(ui, id_at(ID("likely"), 0));
        }
    }
    if (here && !count)   // nothing more to guess: on with the letters
        focus_set(ui, id_at(ID("letter"), (u64)(ui->key_layer * 100)));
}

float tv_keyboard(Ui *ui, float x, float y, const Str *offers, int n_offers)
{
    Str offer = n_offers ? offers[0] : S("");
    int group = ui->group, second = ui_second_language(ui);
    ui->group = GROUP_KEYS;
    if (ui->key_layer == 1 && second < 0)
        ui->key_layer = 0;
    const char *keys = ui->key_layer == 2 ? "1234567890.-/:&'?+" : letters(ui->key_layer ? second : ui->lang);
    const char *end = keys + strlen(keys);
    int total = 0;
    for (const char *p = keys; p < end; total++)
        utf8_next(&p, end);
    // Everything has to fit on the screen, at every size.
    float rows = (float)((total + COLS - 1) / COLS + 1), gap = UX(6), rest = ui->H - y - UX(48 + 14 + 12 + 2 * 46 + 50);
    float k = CLAMP(floorf(rest / rows) - gap, UX(24), UX(44)), w = COLS * (UX(44) + gap) - gap, kw = UX(44);
    Rect box = {x, y, w, UX(48)};
    gfx_rect(ui->g, box, UX(12), ui->t->surface);
    field_draw(ui, inset(box, UX(14), 0), TS_BODY);
    y += UX(48 + 14);
    likely(ui, x, y, kw, k, gap, offers, n_offers);
    y += k + UX(12);
    int n = 0;
    const char *first = keys;
    bool leftwards = (utf8_next(&first, end) == 0x627) != ui->mirror;   // Arabic is read from the right
    bool finished = page_top(ui)->query[0] && !page_top(ui)->live;   // then the results come first
    for (const char *p = keys; p < end; n++) {
        const char *from = p;
        utf8_next(&p, end);
        Str s = {from, (size_t)(p - from)};
        int column = leftwards ? COLS - 1 - n % COLS : n % COLS;
        Rect r = {x + (float)column * (kw + gap), y + (float)(n / COLS) * (k + gap), kw, k};
        u32 st = key(ui, id_at(ID("letter"), (u64)(ui->key_layer * 100 + n)), r, n || finished ? 0 : HIT_FIRST, offer);
        gfx_rect(ui->g, r, UX(10), st & (HOT | FOCUSED) ? ui->t->hover : ui->t->raised);
        draw_text_mid(ui, FONT_BOLD, TS_HEAD, r, ui->t->text, s);
        if (st & CLICKED)
            put(ui, s);
    }
    y += (float)((n + COLS - 1) / COLS) * (k + gap);
    float half = (w - gap) / 2, quarter = (half - gap) / 2, h = UX(40);
    if (wide_key(ui, "key-space", (Rect){x, y, half, h}, -1, T(T_KEY_SPACE), false, offer))
        put(ui, S(" "));
    if (wide_key(ui, "key-erase", (Rect){x + half + gap, y, quarter, h}, IC_BACKSPACE, S(""), false, offer))
        erase(ui);
    if (wide_key(ui, "key-search", (Rect){x + half + gap + quarter + gap, y, quarter, h}, IC_SEARCH, S(""), true, offer))
        do_search(ui, str(ui->field.text));
    y += h + gap;
    // The rarely used ones: digits, the other alphabet, the keyboard of the system (which can listen), empty the box.
    int other = ui->key_layer == 1 ? ui->lang : second, count = second >= 0 ? 4 : 3, at = 0;
    float cw = (w - gap * (float)(count - 1)) / (float)count;
    if (wide_key(ui, "key-digits", (Rect){x, y, cw, h}, -1, ui->key_layer == 2 ? S("abc") : S("123"), false, offer))
        ui->key_layer = ui->key_layer == 2 ? 0 : 2, ui_need(ui, 0);
    at++;
    if (second >= 0) {
        char *code = arena_fmt(&ui->frame, "%s", lang_code(other));
        for (char *p = code; *p; p++)
            *p = (char)(*p - 32);
        if (wide_key(ui, "key-language", (Rect){x + cw + gap, y, cw, h}, -1, str(code), false, offer))
            ui->key_layer = ui->key_layer == 1 ? 0 : 1, ui_need(ui, 0);
        at++;
    }
    if (wide_key(ui, "key-system", (Rect){x + (float)at * (cw + gap), y, cw, h}, IC_KEYBOARD, S(""), false, offer))
        field_activate(ui, true);
    if (wide_key(ui, "key-empty", (Rect){x + (float)(at + 1) * (cw + gap), y, cw, h}, IC_TRASH, S(""), false, offer)) {
        field_set(&ui->field, S(""));
        typed(ui);
    }
    y += h + UX(10);
    draw_box(ui, FONT_REGULAR, TS_TINY, (Rect){x, y, w, UX(40)}, ui->t->text3, T(T_KEY_HINT), 2, true);
    ui->group = group;
    return w;
}

bool tv_key(Ui *ui, const PipeEvent *e)
{
    if (!ui->tv || ui->menu.kind || page_top(ui)->kind != PG_SEARCH || (e->mods & (PIPE_MOD_CTRL | PIPE_MOD_META | PIPE_MOD_ALT)))
        return false;
    bool on_keys = focus_group(ui) == GROUP_KEYS;
    if (e->key == PIPE_KEY_BACKSPACE || e->key == PIPE_KEY_DELETE || (on_keys && e->key == PIPE_KEY_REWIND)) {
        erase(ui);
    } else if (on_keys && e->key == PIPE_KEY_FORWARD) {
        put(ui, S(" "));
    } else if (on_keys && !ui->w.video && (e->key == PIPE_KEY_PLAY_PAUSE || e->key == PIPE_KEY_PLAY)) {
        do_search(ui, str(ui->field.text));
    } else {
        return e->key >= 32 && e->key < 256;   // a real keyboard: the letter arrives as TEXT
    }
    return true;
}
