// Settings by topic: on wide windows the topics are beside their page, on phones each one opens its own.
#include <math.h>

#include "ui.h"

typedef struct Panel { float x, y, w, from; } Panel;

static void group(Ui *ui, Panel *p, TextId title)
{
    p->y += UX(28);
    p->y += heading(ui, p->x, p->y, T(title)) + UX(10);
}

// A line that opens a list of what there is. With a remote left and right change it as well.
static void choices(Ui *ui, Panel *p, u64 id, TextId title, TextId text, const Str *names, int n, int now, int *picked)
{
    float room = p->w - UX(40), side = fminf(UX(230), room * 0.46f), tw = room - side - UX(12);
    float bh = text_h(ui, FONT_BOLD, TS_BODY), sh = draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){0, 0, tw, UX(200)}, 0, T(text), 3, false);
    Rect r = {p->x, p->y, p->w, fmaxf(UX(76), bh + sh + UX(30))};
    p->y += r.h + UX(8);
    bool steps = ui->tv && id != ID("set-view");   // a step there would leave the TV view on the way to another one
    u32 st = hit(ui, id, r, HIT_FOCUS | (steps ? HIT_ADJUST : 0));
    float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 120), x = r.x + UX(20), cy = r.y + r.h / 2, y = cy - (bh + sh + UX(2)) / 2;
    gfx_rect(ui->g, r, UX(RADIUS_CARD), mix_color(ui->t->surface, ui->t->raised, up));
    draw_line(ui, FONT_BOLD, TS_BODY, x, y, tw, ui->t->text, T(title));
    draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){x, y + bh + UX(2), tw, UX(200)}, ui->t->text2, T(text), 3, true);
    Rect value = {r.x + r.w - side - UX(20), cy - UX(20), side, UX(40)};
    gfx_rect(ui->g, value, UX(10), mix_color(ui->t->raised, ui->t->hover, up));
    float inner = side - UX(48);
    draw_line(ui, FONT_BOLD, TS_LABEL, value.x + UX(14), cy - text_h(ui, FONT_BOLD, TS_LABEL) / 2, inner, ui->t->accent_text, names[now]);
    draw_icon(ui, IC_DOWN, value.x + side - UX(20), cy, UX(18), ui->t->text2);
    int from_menu = dropdown_picked(ui, id);
    if (from_menu >= 0) {
        *picked = MIN(from_menu, n - 1);
    } else if (ui->in.adjust == id) {
        ui->in.adjust = 0;
        int to = CLAMP(now + ui->in.adjust_dir, 0, n - 1);
        if (to != now)
            *picked = to;
    } else if (st & CLICKED) {
        menu_choice(ui, id, names, n, now, value);
    }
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

static bool playback(Ui *ui, Panel *q)
{
    static const int heights[] = {0, 480, 720, 1080, 1440, 2160};
    Settings *set = &ui->store.set;
    Str names[COUNT(heights)] = {T(T_AUTO)};
    int now = 0, pick = -1, skip = -1;
    for (int i = 1; i < COUNT(heights); i++) {
        names[i] = str(arena_fmt(&ui->frame, "%dp", heights[i]));
        if (heights[i] == set->max_height)
            now = i;
    }
    group(ui, q, T_PLAYBACK);
    choices(ui, q, ID("set-quality"), T_QUALITY_LIMIT, T_QUALITY_LIMIT_TEXT, names, COUNT(heights), now, &pick);
    bool quality = pick >= 0, changed = false;
    if (quality)
        set->max_height = heights[pick];
    if (toggle(ui, q, ID("set-saver"), T_SAVER, T_SAVER_TEXT, set->saver))
        quality = true, set->saver = !set->saver;
    if (quality && ui->w.video)
        watch_quality(ui, ui->w.max_height);
    if (toggle(ui, q, ID("set-sound"), T_SOUND_ONLY, T_SOUND_ONLY_TEXT, set->sound_only))
        watch_sound_only(ui, !set->sound_only);
    const Str levels[] = {T(T_OFF), T(T_SKIP_1), T(T_SKIP_2), T(T_SKIP_3)};
    choices(ui, q, ID("set-skip"), T_SKIP, T_SKIP_TEXT, levels, COUNT(levels), set->skip, &skip);
    if (skip >= 0)
        changed = true, set->skip = skip;
    if (toggle(ui, q, ID("set-autoplay"), T_AUTOPLAY, T_AUTOPLAY_TEXT, set->autoplay))
        changed = true, set->autoplay = !set->autoplay;
    if (toggle(ui, q, ID("set-captions"), T_CAPTIONS, T_CAPTIONS_TEXT, set->captions))
        changed = true, set->captions = !set->captions;
    return changed || quality;
}

static bool look(Ui *ui, Panel *q)
{
    Settings *set = &ui->store.set;
    static const char *const sizes[] = {"A", "A +", "A ++", "A +++"};
    Str names[COUNT(sizes)];
    int size = -1, view = -1;
    for (int i = 0; i < COUNT(sizes); i++)
        names[i] = str(sizes[i]);
    group(ui, q, T_LOOK);
    choices(ui, q, ID("set-size"), T_SIZE, T_SIZE_TEXT, names, COUNT(sizes), set->size, &size);
    const Str views[] = {T(T_AUTO), T(T_VIEW_DESKTOP), T(T_VIEW_TOUCH), T(T_VIEW_TV)};
    choices(ui, q, ID("set-view"), T_VIEW, T_VIEW_TEXT, views, COUNT(views), set->view, &view);
    if (size >= 0)
        set->size = size;
    if (view >= 0)
        set->view = view;
    bool light = toggle(ui, q, ID("set-light"), T_LIGHT, T_THEME, set->light);
    set->light ^= light;
    return light || size >= 0 || view >= 0;
}

static bool finding(Ui *ui, Panel *q)
{
    Settings *set = &ui->store.set;
    group(ui, q, T_HOME_SEARCH);
    bool suggest = toggle(ui, q, ID("set-suggest"), T_SUGGEST, T_SUGGEST_TEXT, set->suggest);
    set->suggest ^= suggest;
    if (suggest)
        suggest_clear(&ui->suggest);
    bool votes = toggle(ui, q, ID("set-votes"), T_VOTES, T_VOTES_TEXT, set->votes);
    set->votes ^= votes;
    return suggest || votes;
}

static bool privacy(Ui *ui, Panel *q)
{
    group(ui, q, T_PRIVACY);
    Str label = T(ui->clear_sure ? T_CLEAR_SURE : T_CLEAR);
    float bw = button_w(ui, -1, label), tw = q->w - bw - UX(56), th = text_h(ui, FONT_BOLD, TS_BODY);
    float sh = draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){0, 0, tw, UX(200)}, 0, T(T_CLEAR_HISTORY_TEXT), 4, false);
    Rect r = {q->x, q->y, q->w, fmaxf(UX(76), th + sh + UX(30))};
    float ty = r.y + (r.h - th - sh - UX(2)) / 2;
    gfx_rect(ui->g, r, UX(RADIUS_CARD), ui->t->surface);
    draw_line(ui, FONT_BOLD, TS_BODY, r.x + UX(20), ty, tw, ui->t->text, T(T_CLEAR_HISTORY));
    draw_box(ui, FONT_REGULAR, TS_SMALL, (Rect){r.x + UX(20), ty + UX(2) + th, tw, UX(200)}, ui->t->text2, T(T_CLEAR_HISTORY_TEXT), 4, true);
    if (button(ui, ID("set-clear"), (Rect){r.x + r.w - bw - UX(20), r.y + (r.h - UX(44)) / 2, bw, UX(44)}, -1, label,
               ui->clear_sure ? BTN_FILLED : BTN_PLAIN, 0)) {
        if (ui->clear_sure) {
            store_clear_history(&ui->store);
            ui_toast(ui, T_CLEARED);
        }
        ui->clear_sure = !ui->clear_sure;
    }
    q->y += r.h;
    return false;
}

static bool versions(Ui *ui, Panel *q)
{
    about(ui, q);
    return false;
}

static const struct { Icon icon; TextId name; bool (*draw)(Ui *, Panel *); } topics[] = {
    {IC_GLOBE, T_LANGUAGE, languages}, {IC_PLAY, T_PLAYBACK, playback}, {IC_TUNE, T_LOOK, look},
    {IC_SEARCH, T_HOME_SEARCH, finding}, {IC_USER, T_PRIVACY, privacy}, {IC_REFRESH, T_ABOUT, versions}};

Str settings_title(const Ui *ui, const Page *p)
{
    return T(p->tab > 0 && p->tab <= COUNT(topics) ? topics[p->tab - 1].name : T_SETTINGS);
}

static float topic_list(Ui *ui, Page *p, float x, float y, float w)
{
    float h = UX(60), top = y;
    int group_before = ui->group;
    ui->group = GROUP_PAGE + 1;
    for (int i = 0; i < COUNT(topics); i++, y += h + UX(6)) {
        Rect r = {x, y, w, h};
        bool on = ui->wide && p->tab == i + 1;
        u64 id = id_at(ID("topic-page"), (u64)i);
        u32 st = hit(ui, id, r, HIT_FOCUS | (on ? HIT_ENTRY | HIT_FIRST : 0));
        float up = anim(ui, id, on ? 1 : st & (HOT | HELD | FOCUSED) ? 0.6f : 0, 140);
        gfx_rect(ui->g, r, UX(RADIUS_CARD), mix_color(ui->wide ? ui->t->bg : ui->t->surface, ui->t->raised, up));
        draw_icon(ui, topics[i].icon, x + UX(30), y + h / 2, UX(22), on ? ui->t->accent_text : ui->t->text2);
        draw_line(ui, FONT_BOLD, TS_BODY, x + UX(56), y + (h - text_h(ui, FONT_BOLD, TS_BODY)) / 2, w - UX(100), ui->t->text, T(topics[i].name));
        if (!ui->wide)
            draw_icon(ui, IC_RIGHT, x + w - UX(24), y + h / 2, UX(20), ui->t->text3);
        if (!ui->wide && (st & CLICKED)) {
            Page *next = page_new(PG_SETTINGS, "");
            next->tab = i + 1;
            nav_push(ui, next);
        } else if (ui->wide && (st & (CLICKED | (ui->tv ? FOCUSED : 0))) && !on) {
            p->tab = i + 1;
            ui->clear_sure = false;
            scroll_to(&p->scroll, 0);
            ui_need(ui, 0);
        }
    }
    ui->group = group_before;
    return y - top;
}

void settings_page(Ui *ui, Page *p)
{
    Rect v = ui->view;
    p->tab = CLAMP(p->tab, ui->wide ? 1 : 0, COUNT(topics));
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad, head = UX(ui->tv ? 36 : 12);
    if (ui->wide) {
        float side = fminf(UX(270), w * 0.34f);
        topic_list(ui, p, x, v.y + head, side);
        x += side + UX(28);
        w = fminf(w - side - UX(28), UX(760));
        ui->view = v = (Rect){x - UX(12), v.y, v.x + v.w - x + UX(12), v.h};
        ui->pad = UX(12);
    }
    float off = area_begin(ui, &p->scroll, v, false), top = v.y - off;
    if (!p->tab) {
        area_end(ui, topic_list(ui, p, x, top + head, w) + 2 * head);
        return;
    }
    Panel q = {.x = x, .y = top - UX(ui->wide ? 0 : 12), .w = w};
    if (topics[p->tab - 1].draw(ui, &q)) {
        store_changed(&ui->store);
        ui_need(ui, 0);
    }
    area_end(ui, q.y - top + UX(48));
}
