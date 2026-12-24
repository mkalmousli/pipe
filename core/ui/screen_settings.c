#include <math.h>

#include "ui.h"

typedef struct Panel { float x, y, w, from; } Panel;

static void group(Ui *ui, Panel *p, TextId title)
{
    p->y += UX(28);
    p->y += heading(ui, p->x, p->y, T(title)) + UX(10);
}

// One line for a remote: left and right change the value, OK goes on to the next one.
static void stepper(Ui *ui, Panel *p, u64 id, TextId title, TextId text, const Str *names, int n, int now, int *picked)
{
    Rect r = {p->x, p->y, p->w, UX(72)};
    gfx_rect(ui->g, r, UX(RADIUS_CARD), ui->t->surface);
    p->y += r.h + UX(8);
    u32 st = hit(ui, id, r, HIT_FOCUS | HIT_ADJUST);
    float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 120), x = r.x + UX(20), cy = r.y + r.h / 2, vw = UX(210);
    if (up > 0)
        gfx_rect(ui->g, r, UX(RADIUS_CARD), with_alpha(ui->t->hover, 0.5f * up));
    float bh = text_h(ui, FONT_BOLD, TS_BODY), y = r.y + (r.h - bh - text_h(ui, FONT_REGULAR, TS_SMALL) - UX(2)) / 2;
    draw_line(ui, FONT_BOLD, TS_BODY, x, y, r.w - vw - UX(50), ui->t->text, T(title));
    draw_line(ui, FONT_REGULAR, TS_SMALL, x, y + bh + UX(2), r.w - vw - UX(50), ui->t->text2, T(text));
    Rect value = {r.x + r.w - vw - UX(16), r.y, vw, r.h};
    float lw = fminf(text_w(ui, FONT_BOLD, TS_BODY, names[now]), vw - UX(56));
    draw_line(ui, FONT_BOLD, TS_BODY, value.x + (vw - lw) / 2, cy - bh / 2, vw - UX(56), ui->t->accent_text, names[now]);
    Color arrow = mix_color(ui->t->text3, ui->t->text, up);
    draw_icon(ui, IC_RIGHT, value.x + vw - UX(12), cy, UX(18), now < n - 1 ? arrow : with_alpha(arrow, 0.25f));
    draw_icon(ui, IC_LEFT, value.x + UX(12), cy, UX(18), now ? arrow : with_alpha(arrow, 0.25f));
    if (ui->in.adjust == id) {
        ui->in.adjust = 0;
        int to = CLAMP(now + ui->in.adjust_dir, 0, n - 1);
        if (to != now)
            *picked = to;
    } else if (st & CLICKED) {
        *picked = (now + 1) % n;
    }
}

static void choices(Ui *ui, Panel *p, u64 id, TextId title, TextId text, const Str *names, int n, int now, int *picked)
{
    if (ui->tv) {
        stepper(ui, p, id, title, text, names, n, now, picked);
        return;
    }
    float x = p->x + UX(20), w = p->w - UX(40), right = x + w, top = p->y;
    float th = text_h(ui, FONT_BOLD, TS_BODY), sh = text_h(ui, FONT_REGULAR, TS_SMALL);
    float cx = x, lines = 1;
    for (int i = 0; i < n; i++) {   // measure, to know how high the panel gets
        float end = cx;
        chip(ui, 0, &end, 0, names[i], false, false);
        if (end - UX(8) > right && cx > x) {
            lines++;
            end = x + (end - cx);
        }
        cx = end;
    }
    float h = UX(16) + th + UX(2) + sh + UX(14) + lines * UX(44) + UX(8);
    gfx_rect(ui->g, (Rect){p->x, top, p->w, h}, UX(RADIUS_CARD), ui->t->surface);
    draw_line(ui, FONT_BOLD, TS_BODY, x, top + UX(16), w, ui->t->text, T(title));
    draw_line(ui, FONT_REGULAR, TS_SMALL, x, top + UX(18) + th, w, ui->t->text2, T(text));
    float y = top + UX(32) + th + sh;
    cx = x;
    for (int i = 0; i < n; i++) {
        float end = cx;
        chip(ui, 0, &end, y, names[i], false, false);
        if (end - UX(8) > right && cx > x) {
            cx = x;
            y += UX(44);
        }
        if (chip(ui, id_at(id, (u64)i), &cx, y, names[i], i == now, true))
            *picked = i;
    }
    p->y += h + UX(8);
}

static bool toggle(Ui *ui, Panel *p, u64 id, TextId title, TextId text, bool on)
{
    Rect r = {p->x, p->y, p->w, UX(72)};
    gfx_rect(ui->g, r, UX(RADIUS_CARD), ui->t->surface);
    p->y += r.h + UX(8);
    return toggle_row(ui, id, r, title, text, on);
}

static Str update_line(Ui *ui, const UpStatus *s)
{
    switch (s->state) {
    case UP_OFF: return T(T_UPDATES_OFF);
    case UP_CHECKING: return T(T_CHECKING);
    case UP_DOWNLOADING: return str(arena_fmt(&ui->frame, "%s %d %%", ui_text(T_UPDATE_DOWNLOADING), (int)(s->progress * 100)));
    case UP_HANDED_OVER: return T(T_UPDATE_READY);
    default:
        return str(arena_fmt(&ui->frame, "%s: %s", ui_text(T_LAST_CHECK), fmt_age(ui, s->checked_at).p));
    }
}

static void fact(Ui *ui, Rect r, TextId name, Str value, Str state)
{
    float x = r.x + UX(20), h = text_h(ui, FONT_BOLD, TS_BODY), y = r.y + (r.h - h - text_h(ui, FONT_REGULAR, TS_SMALL)) / 2;
    float w = draw_text(ui, FONT_BOLD, TS_BODY, x, y, ui->t->text, T(name));
    draw_line(ui, FONT_REGULAR, TS_BODY, x + w + UX(10), y, r.w - w - UX(50), ui->t->text2, value);
    draw_line(ui, FONT_REGULAR, TS_SMALL, x, y + h, r.w - UX(40), ui->t->text3, state);
}

static void about(Ui *ui, Panel *p)
{
    group(ui, p, T_ABOUT);
    UpStatus up = ui->up ? update_status(ui->up) : (UpStatus){0};
    XStatus x = ui->x ? extract_status(ui->x) : (XStatus){0};
    Rect r = {p->x, p->y, p->w, UX(200)};
    gfx_rect(ui->g, r, UX(RADIUS_CARD), ui->t->surface);
    fact(ui, (Rect){r.x, r.y + UX(4), r.w, UX(64)}, T_VERSION, str(core_version()),
         up.state == UP_FAILED && up.problem[0] ? str(arena_fmt(&ui->frame, "%s", up.problem)) : update_line(ui, &up));
    Str state = x.checking ? T(T_CHECKING)
                : x.problem[0] ? str(arena_fmt(&ui->frame, "%s", x.problem))
                               : str(arena_fmt(&ui->frame, "%s: %s", ui_text(T_LAST_CHECK), fmt_age(ui, x.checked_at).p));
    fact(ui, (Rect){r.x, r.y + UX(68), r.w, UX(64)}, T_EXTRACTOR,
         x.version[0] ? str(arena_fmt(&ui->frame, "%s", x.version)) : T(T_STARTING), state);
    float by = r.y + UX(140), bw = button_w(ui, IC_REFRESH, T(T_CHECK_NOW));
    if (button(ui, ID("check-now"), (Rect){r.x + UX(20), by, bw, UX(44)}, IC_REFRESH, T(T_CHECK_NOW), BTN_PLAIN, 0)) {
        if (ui->up)
            update_check_now(ui->up);
        if (ui->x)
            extract_check_now(ui->x);
    }
    draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){r.x + UX(36) + bw, by + UX(5), r.w - bw - UX(56), UX(44)}, ui->t->text3,
             T(T_UPDATES_TEXT), 2, true);
    p->y += r.h;
    bool busy = x.checking || up.state == UP_CHECKING || up.state == UP_DOWNLOADING;
    ui_need(ui, busy ? UINT64_C(200000000) : UINT64_C(20000000000));   // ages grow
}

// The language of the texts and, on a TV, the second alphabet of the letters.
static bool languages(Ui *ui, Panel *q)
{
    Settings *set = &ui->store.set;
    Str names[UI_LANGUAGES + 2] = {T(T_LANGUAGE_AUTO)};
    for (int i = 0; i < UI_LANGUAGES; i++)
        names[i + 1] = str(lang_name(i));
    int pick = -1;
    group(ui, q, T_LANGUAGE);
    choices(ui, q, ID("set-language"), T_LANGUAGE, T_LANGUAGE_TEXT, names, UI_LANGUAGES + 1, lang_find(set->language) + 1, &pick);
    if (pick >= 0) {
        scopy(set->language, sizeof set->language, pick ? lang_code(pick - 1) : "");
        if (ui->store.topics)
            feed_restart(ui);   // the topics are searched in this language
    }
    if (!ui->tv)
        return pick >= 0;
    int second = -1, n = 0, now = 0;
    int codes[UI_LANGUAGES + 1] = {-1};
    names[n++] = T(T_OFF);
    for (int i = 0; i < UI_LANGUAGES; i++) {
        if (i == ui->lang)
            continue;
        if (i == ui_second_language(ui))
            now = n;
        codes[n] = i;
        names[n++] = str(lang_name(i));
    }
    choices(ui, q, ID("set-keyboard"), T_KEYBOARD, T_KEYBOARD_TEXT, names, n, now, &second);
    if (second >= 0)
        scopy(set->keyboard, sizeof set->keyboard, second ? lang_code(codes[second]) : "-");
    return pick >= 0 || second >= 0;
}

void settings_page(Ui *ui, Page *p)
{
    static const int heights[] = {0, 480, 720, 1080, 1440, 2160};
    Rect v = ui->view;
    Store *s = &ui->store;
    Settings *set = &s->set;
    float off = area_begin(ui, &p->scroll, v, false), top = v.y - off;
    float w = fminf(v.w - 2 * ui->pad, UX(720));
    Panel q = {.x = v.x + (ui->wide && !ui->tv ? (v.w - w) / 2 : ui->pad), .y = top, .w = w};
    int pick = -1;
    bool changed = languages(ui, &q);
    group(ui, &q, T_PLAYBACK);
    Str names[COUNT(heights)] = {T(T_AUTO)};
    int now = 0;
    for (int i = 1; i < COUNT(heights); i++) {
        names[i] = str(arena_fmt(&ui->frame, "%dp", heights[i]));
        if (heights[i] == set->max_height)
            now = i;
    }
    choices(ui, &q, ID("set-quality"), T_QUALITY_LIMIT, T_QUALITY_LIMIT_TEXT, names, COUNT(heights), now, &pick);
    bool quality = pick >= 0;
    if (quality)
        set->max_height = heights[pick];
    if (toggle(ui, &q, ID("set-saver"), T_SAVER, T_SAVER_TEXT, set->saver))
        quality = true, set->saver = !set->saver;
    changed |= quality;
    if (quality && ui->w.video)
        watch_quality(ui, ui->w.max_height);
    if (toggle(ui, &q, ID("set-autoplay"), T_AUTOPLAY, T_AUTOPLAY_TEXT, set->autoplay))
        changed = true, set->autoplay = !set->autoplay;
    if (toggle(ui, &q, ID("set-suggest"), T_SUGGEST, T_SUGGEST_TEXT, set->suggest)) {
        changed = true, set->suggest = !set->suggest;
        suggest_clear(&ui->suggest);
    }
    if (toggle(ui, &q, ID("set-captions"), T_CAPTIONS, T_CAPTIONS_TEXT, set->captions))
        changed = true, set->captions = !set->captions;
    group(ui, &q, T_LOOK);
    if (toggle(ui, &q, ID("set-light"), T_LIGHT, T_THEME, set->light))
        changed = true, set->light = !set->light;
    group(ui, &q, T_PRIVACY);
    Rect r = {q.x, q.y, q.w, UX(76)};
    gfx_rect(ui->g, r, UX(RADIUS_CARD), ui->t->surface);
    Str label = T(ui->clear_sure ? T_CLEAR_SURE : T_CLEAR);
    float bw = button_w(ui, -1, label), tw = r.w - bw - UX(56), th = text_h(ui, FONT_BOLD, TS_BODY);
    draw_line(ui, FONT_BOLD, TS_BODY, r.x + UX(20), r.y + UX(12), tw, ui->t->text, T(T_CLEAR_HISTORY));
    draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){r.x + UX(20), r.y + UX(14) + th, tw, UX(60)}, ui->t->text2,
             T(T_CLEAR_HISTORY_TEXT), 2, true);
    if (button(ui, ID("set-clear"), (Rect){r.x + r.w - bw - UX(20), r.y + UX(16), bw, UX(44)}, -1, label,
               ui->clear_sure ? BTN_FILLED : BTN_PLAIN, 0)) {
        if (ui->clear_sure) {
            store_clear_history(s);
            ui_toast(ui, T_CLEARED);
        }
        ui->clear_sure = !ui->clear_sure;
    }
    q.y += r.h;
    about(ui, &q);
    if (changed) {
        store_changed(s);
        ui_need(ui, 0);
    }
    area_end(ui, q.y - top + UX(48));
}
