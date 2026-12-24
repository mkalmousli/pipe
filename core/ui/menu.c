// Menus: a small panel beside its button, a sheet from below on phones.
#include <math.h>
#include <stdlib.h>

#include "ui.h"

typedef struct Entry { int icon; Str label, value; bool on; int action; } Entry;
enum { A_SAVE = 1, A_CHANNEL, A_COPY, A_BROWSER, A_FORGET, A_QUALITY, A_SPEED, A_CAPTIONS, A_CHAPTERS, A_SLEEP, A_NEXT, A_QUEUE, A_UNQUEUE, A_HIDE, A_HIDE_CHANNEL, A_LISTS, A_NEW_LIST,
       A_PICK = 100 };
enum { MAX_ENTRIES = MAX_CHAPTERS + 4 };
static const int naps[] = {0, -1, 15, 30, 45, 60, 90};
static const float speeds[] = {0.5f, 0.75f, 1, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3};

void menu_end(Ui *ui)
{
    free(ui->menu.item);
    free(ui->menu.names);
    ui->menu = (Menu){0};
}

void menu_video(Ui *ui, const Item *it, int place, float x, float y)
{
    menu_end(ui);
    ui->mo.sheet = (Spring){1, 0, 0};
    ui->mo.closing = false;
    ui->menu = (Menu){.kind = MENU_VIDEO, .item = item_dup(it), .place = place, .x = x, .y = y, .back = ui->focus};
    ui->focus = 0;
    ui_need(ui, 0);
}

// A sheet from below on phones, a panel beside the button elsewhere.
void menu_choice(Ui *ui, u64 target, const Str *names, int n, int now, Rect at)
{
    Buf b = {0};
    for (int i = 0; i < n; i++) {
        buf_add(&b, names[i].p, names[i].n);
        buf_str(&b, i < n - 1 ? "\n" : "");
    }
    menu_end(ui);
    ui->mo.sheet = (Spring){1, 0, 0};
    ui->mo.closing = false;
    ui->menu = (Menu){.kind = MENU_CHOICE, .names = xstrdup(b.p ? b.p : ""), .now = now, .target = target, .x = at.x + at.w / 2,
                      .y = at.y, .back = ui->focus};
    buf_free(&b);
    ui->focus = 0;
    ui_need(ui, 0);
}

void menu_open(Ui *ui, MenuKind kind)
{
    Item *item = kind == MENU_LISTS || kind == MENU_NEW_LIST ? ui->menu.item : NULL;   // it goes on to the next menu
    int place = ui->menu.place;
    if (item)
        ui->menu.item = NULL;
    u64 back = ui->menu.kind ? ui->menu.back : ui->focus;
    float x = ui->menu.kind ? ui->menu.x : ui->plain ? ui->W - ui->in.click_x : ui->in.click_x, y = ui->menu.kind ? ui->menu.y : ui->in.click_y;
    ui->mo.sheet = (Spring){ui->menu.kind ? 0.3f : 1, 0, 0};
    ui->mo.closing = false;
    menu_end(ui);
    ui->menu = (Menu){.kind = kind, .item = item, .place = place, .back = back, .x = x, .y = y};
    ui->focus = 0;
    ui_need(ui, 0);
}

static Str speed_name(Ui *ui, float r)
{
    return r == 1 ? T(T_NORMAL) : str(arena_fmt(&ui->frame, "%g×", (double)r));
}

static Str quality_name(Ui *ui)
{
    const Watch *w = &ui->w;
    Str now = w->ps.height > 0 ? str(arena_fmt(&ui->frame, "%dp", w->ps.height)) : S("");
    if (w->max_height > 0)
        return str(arena_fmt(&ui->frame, "%dp", w->max_height));
    return now.n ? str(arena_fmt(&ui->frame, "%s (%s)", ui_text(T_AUTO), now.p)) : T(T_AUTO);
}

static Str nap_name(Ui *ui, int minutes)
{
    return minutes < 0 ? T(T_SLEEP_END) : minutes ? fmt_counted(ui, T_N_MINUTES, minutes) : T(T_OFF);
}

static Str nap_left(Ui *ui)
{
    if (ui->sleep_end)
        return T(T_SLEEP_END);
    return ui->sleep_at > ui->now ? nap_name(ui, (int)((ui->sleep_at - ui->now) / UINT64_C(60000000000)) + 1) : T(T_OFF);
}

// Names to choose from: nobody wants to type one with a remote.
static Str list_name(Ui *ui, int i)
{
    return i == 0 ? T(T_FAVOURITES) : i == 1 ? T(T_WATCH_LATER) : topic_name(ui->lang, i - 2);
}

static int entries(Ui *ui, Entry *e)
{
    const Menu *m = &ui->menu;
    const Watch *w = &ui->w;
    int n = 0;
    switch (m->kind) {
    case MENU_VIDEO: {
        bool saved = items_find(&ui->store.saved, item_key(&m->item->v)) >= 0;
        if (!m->item->v.is_list && m->place == CARD_QUEUE) {
            e[n++] = (Entry){IC_CLOSE, T(T_QUEUE_REMOVE), {0}, false, A_UNQUEUE};
        } else if (!m->item->v.is_list) {
            e[n++] = (Entry){IC_NEXT, T(T_PLAY_NEXT), {0}, false, A_NEXT};
            e[n++] = (Entry){IC_PLUS, T(T_QUEUE_ADD), {0}, false, A_QUEUE};
        }
        e[n++] = (Entry){saved ? IC_SAVED : IC_SAVE, T(saved ? T_REMOVE_SAVED : T_SAVE), {0}, false, A_SAVE};
        if (!m->item->v.is_list)
            e[n++] = (Entry){IC_LIBRARY, T(T_SAVE_TO), {0}, false, A_LISTS};
        if (m->item->v.channel_url.n)
            e[n++] = (Entry){IC_USER, T(T_GO_CHANNEL), {0}, false, A_CHANNEL};
        e[n++] = (Entry){IC_LINK, T(T_COPY_LINK), {0}, false, A_COPY};
        if (!ui->tv)
            e[n++] = (Entry){IC_GLOBE, T(T_OPEN_BROWSER), {0}, false, A_BROWSER};
        if (m->place == CARD_FEED) {
            e[n++] = (Entry){IC_CLOSE, T(T_NOT_INTERESTED), {0}, false, A_HIDE};
            if (m->item->v.channel_url.n)
                e[n++] = (Entry){IC_TRASH, T(T_HIDE_CHANNEL), {0}, false, A_HIDE_CHANNEL};
        }
        if (m->place == CARD_HISTORY)
            e[n++] = (Entry){IC_TRASH, T(T_REMOVE_HISTORY), {0}, false, A_FORGET};
        break;
    }
    case MENU_PLAYER:
        e[n++] = (Entry){IC_TUNE, T(T_QUALITY), quality_name(ui), false, A_QUALITY};
        e[n++] = (Entry){IC_FORWARD, T(T_SPEED), speed_name(ui, w->rate), false, A_SPEED};
        e[n++] = (Entry){IC_CAPTIONS, T(T_CAPTIONS), w->track >= 0 ? str(w->tracks[w->track].name) : T(w->n_tracks ? T_OFF : T_NO_CAPTIONS),
                         false, A_CAPTIONS};
        if (w->n_chapters) {
            int at = watch_chapter(ui, watch_position(ui));
            e[n++] = (Entry){IC_LIBRARY, T(T_CHAPTERS), at < 0 ? S("") : str(w->chapters[at].title), false, A_CHAPTERS};
        }
        e[n++] = (Entry){IC_CLOCK, T(T_SLEEP), nap_left(ui), false, A_SLEEP};
        break;
    case MENU_QUALITY:
        e[n++] = (Entry){-1, T(T_AUTO), {0}, w->max_height <= 0, A_PICK};
        for (int i = 0; i < w->n_heights; i++)
            e[n++] = (Entry){-1, str(arena_fmt(&ui->frame, "%dp", w->heights[i])), {0}, w->max_height == w->heights[i], A_PICK + 1 + i};
        break;
    case MENU_SPEED:
        for (int i = 0; i < COUNT(speeds); i++)
            e[n++] = (Entry){-1, speed_name(ui, speeds[i]), {0}, fabsf(w->rate - speeds[i]) < 0.01f, A_PICK + i};
        break;
    case MENU_CAPTIONS:
        e[n++] = (Entry){-1, T(T_OFF), {0}, w->track < 0, A_PICK};
        for (int i = 0; i < w->n_tracks; i++)
            e[n++] = (Entry){-1, str(w->tracks[i].name), w->tracks[i].automatic ? T(T_AUTO_CAPTION) : S(""), w->track == i, A_PICK + 1 + i};
        break;
    case MENU_CHAPTERS: {
        int at = watch_chapter(ui, watch_position(ui));
        for (int i = 0; i < w->n_chapters; i++)
            e[n++] = (Entry){-1, str(w->chapters[i].title), fmt_time(ui, w->chapters[i].at_us / 1000000), at == i, A_PICK + i};
        break;
    }
    case MENU_SLEEP:
        for (int i = 0; i < COUNT(naps); i++)
            e[n++] = (Entry){-1, nap_name(ui, naps[i]), {0}, naps[i] < 0 ? ui->sleep_end : !naps[i] && !ui->sleep_at && !ui->sleep_end,
                             A_PICK + i};
        break;
    case MENU_LISTS:
        for (int i = 0; i < ui->store.n_lists; i++) {
            const Collection *l = &ui->store.lists[i];
            e[n++] = (Entry){IC_LIBRARY, str(l->name), str(arena_fmt(&ui->frame, "%d", l->items.n)),
                             items_find(&l->items, item_key(&m->item->v)) >= 0, A_PICK + i};
        }
        e[n++] = (Entry){IC_PLUS, T(T_NEW_LIST), {0}, false, A_NEW_LIST};
        break;
    case MENU_NEW_LIST:
        for (int i = 0; i < 2 + UI_TOPICS; i++)
            e[n++] = (Entry){IC_PLUS, list_name(ui, i), {0}, false, A_PICK + i};
        break;
    case MENU_CHOICE: {
        Str rest = str(m->names);
        for (int i = 0; rest.n && n < MAX_ENTRIES; i++)
            e[n++] = (Entry){-1, str_cut(&rest, '\n'), {0}, m->now == i, A_PICK + i};
        break;
    }
    case MENU_KINDS:
    case MENU_NONE: break;
    }
    return n;
}

static void act(Ui *ui, int a)
{
    Menu *m = &ui->menu;
    ui->menu_close = true;
    switch (a) {
    case A_SAVE: ui_toast(ui, store_toggle_saved(&ui->store, m->item) ? T_NOW_SAVED : T_NOW_UNSAVED); return;
    case A_CHANNEL: open_channel(ui, &m->item->v); return;
    case A_COPY:
        ui->host->set_clipboard(ui->host, m->item->v.url.p);
        ui_toast(ui, T_COPIED);
        return;
    case A_BROWSER: ui->host->open_url(ui->host, m->item->v.url.p); return;
    case A_FORGET:
        items_remove(&ui->store.history, items_find(&ui->store.history, item_key(&m->item->v)));
        store_changed(&ui->store);
        return;
    case A_QUALITY: ui->menu_next = MENU_QUALITY; return;
    case A_SPEED: ui->menu_next = MENU_SPEED; return;
    case A_CAPTIONS: ui->menu_next = ui->w.n_tracks ? MENU_CAPTIONS : MENU_NONE; return;
    case A_LISTS: ui->menu_next = ui->store.n_lists ? MENU_LISTS : MENU_NEW_LIST; return;
    case A_NEW_LIST: ui->menu_next = MENU_NEW_LIST; return;
    case A_CHAPTERS: ui->menu_next = MENU_CHAPTERS; return;
    case A_SLEEP: ui->menu_next = MENU_SLEEP; return;
    case A_NEXT:
    case A_QUEUE:
        store_queue(&ui->store, m->item, a == A_NEXT);
        ui_toast(ui, T_QUEUED);
        return;
    case A_UNQUEUE: store_unqueue(&ui->store, item_key(&m->item->v)); return;
    case A_HIDE:
    case A_HIDE_CHANNEL:
        store_hide(&ui->store, &m->item->v, a == A_HIDE_CHANNEL);
        for (int i = ui->w.related.n - 1; i >= 0; i--)
            if (store_hidden(&ui->store, &ui->w.related.v[i]->v))
                items_remove(&ui->w.related, i);
        ui_toast(ui, T_NOW_HIDDEN);
        return;
    default: break;
    }
    a -= A_PICK;
    if (m->kind == MENU_CHOICE) {
        ui->picked = m->target;
        ui->picked_at = a;
    } else if (m->kind == MENU_LISTS || m->kind == MENU_NEW_LIST) {
        int list = m->kind == MENU_LISTS ? a : store_list_new(&ui->store, list_name(ui, a));
        bool there = list >= 0 && items_find(&ui->store.lists[list].items, item_key(&m->item->v)) >= 0;
        if (list >= 0 && !(there && m->kind == MENU_NEW_LIST))
            ui_toast(ui, store_list_toggle(&ui->store, list, m->item) ? T_NOW_SAVED : T_NOW_UNSAVED);
    }
    if (m->kind == MENU_QUALITY)
        watch_quality(ui, a ? ui->w.heights[MIN(a, ui->w.n_heights) - 1] : -1);
    else if (m->kind == MENU_SPEED)
        watch_rate(ui, speeds[CLAMP(a, 0, COUNT(speeds) - 1)]);
    else if (m->kind == MENU_CAPTIONS)
        watch_track(ui, a - 1);
    else if (m->kind == MENU_CHAPTERS && a < ui->w.n_chapters)
        watch_seek(ui, ui->w.chapters[a].at_us);
    else if (m->kind == MENU_SLEEP)
        watch_sleep(ui, naps[CLAMP(a, 0, COUNT(naps) - 1)]);
}

static void finish(Ui *ui)
{
    MenuKind next = ui->menu_next;
    ui->menu_next = MENU_NONE;
    ui->menu_close = false;
    bool sheet = touch_ui(ui) && !ui->wide;
    if (sheet && !next && ui->menu.kind && ui->mo.sheet.x < 0.98f) {   // first it goes down
        ui->mo.closing = true;
        ui_need(ui, 0);
        return;
    }
    ui->mo.closing = false;
    if (next) {
        menu_open(ui, next);
    } else if (ui->menu.kind) {
        u64 back = ui->menu.back;
        menu_end(ui);
        if (back)
            focus_set(ui, back);
        ui->ring_t = 0;
    }
    ui_need(ui, 0);
}

void menu_draw(Ui *ui)
{
    Menu *m = &ui->menu;
    if (ui->menu_close || ui->menu_next || (ui->mo.closing && ui->mo.sheet.x >= 0.98f))
        finish(ui);
    if (!m->kind)
        return;
    Entry *e = arena_alloc(&ui->frame, MAX_ENTRIES * sizeof *e);
    int n = entries(ui, e);
    bool sheet = !ui->wide;
    float row = UX(48), pad = UX(8), w = sheet ? ui->W : UX(320), edge = UX(ui->tv ? 32 : 12);
    if (sheet && touch_ui(ui))
        pad = UX(18);
    float h = fminf((float)n * row, ui->H * 0.62f), bottom = sheet ? ui->in_b + UX(8) : pad;
    Rect r = {CLAMP(m->x - w / 2, edge, fmaxf(edge, ui->W - w - edge)), m->y, w, h + pad + bottom};
    if (sheet)
        r = (Rect){0, ui->H - r.h, w, r.h};
    else if (m->kind == MENU_CHOICE)
        r.y = m->y + UX(48);
    else if (m->kind != MENU_VIDEO && !m->item)
        r.y = m->y - r.h - UX(28);
    bool beside = tv_menu_beside(ui);
    if (beside) {   // the video goes on in view
        r = tv_panel_rect(ui);
        r.h = fminf(r.h, (float)n * row + 2 * pad);
        h = r.h - 2 * pad;
    }
    r.y = roundf(CLAMP(r.y, edge * !sheet, fmaxf(0, ui->H - r.h - edge * !sheet)));
    float down = sheet && touch_ui(ui) ? CLAMP(ui->mo.sheet.x, 0.f, 1.f) : 0, round = touch_ui(ui) ? UX(20) : 0;
    if (down > 0)
        r.y = roundf(r.y + (r.h + UX(20)) * down);
    ui->mo.inert = ui->mo.closing;
    ui->layer = 1;
    ui->group = GROUP_PAGE + 9;
    if (sheet || (ui->tv && !beside))
        gfx_rect(ui->g, (Rect){0, 0, ui->W, ui->H}, 0, with_alpha(0x000000ff, 0.5f * (1 - down)));
    gfx_shadow(ui->g, r, UX(16), UX(28), ui->t->shadow);
    gfx_rect(ui->g, sheet ? (Rect){r.x, r.y, r.w, r.h + round} : r, sheet ? round : UX(14), ui->t->surface);
    if (sheet && round > 0)   // something to take hold of
        gfx_rect(ui->g, (Rect){ui->W / 2 - UX(18), r.y + UX(7), UX(36), UX(4)}, UX(2), ui->t->hover);
    if (!sheet)
        gfx_border(ui->g, r, UX(14), fmaxf(1, UX(1)), ui->t->line);
    hit(ui, ID("menu"), r, HIT_BLOCK);
    Rect view = {r.x, r.y + pad, r.w, h};
    float off = area_begin(ui, &m->scroll, view, false);
    int chosen = 0, first = 0;
    for (int i = n - 1; i >= 0 && m->kind != MENU_VIDEO && m->kind != MENU_PLAYER && m->kind != MENU_LISTS; i--)
        if (e[i].on)
            first = i;   // where one chooses, it begins at what is chosen
    for (int i = 0; i < n; i++) {
        Rect line = {r.x + UX(8), view.y + (float)i * row - off, r.w - UX(16), row};
        u64 id = id_at(ID("entry"), (u64)(i + 100 * (int)m->kind));
        u32 st = hit(ui, id, line, HIT_FOCUS | (e[i].on ? HIT_ENTRY : 0) | (i == first ? HIT_FIRST : 0));
        if (st & CLICKED)
            chosen = e[i].action;
        if (!visible(ui, line))
            continue;
        if (st & (HOT | HELD))
            gfx_rect(ui->g, line, UX(10), ui->t->raised);
        float x = line.x + UX(12), cy = line.y + row / 2, th = text_h(ui, FONT_REGULAR, TS_BODY);
        int icon = e[i].on ? IC_CHECK : e[i].icon;
        if (icon >= 0)
            draw_icon(ui, (Icon)icon, x + UX(10), cy, UX(20), e[i].on ? ui->t->accent_text : ui->t->text2);
        float vw = e[i].value.n ? fminf(text_w(ui, FONT_REGULAR, TS_SMALL, e[i].value), line.w * 0.5f) : 0;
        draw_line(ui, FONT_REGULAR, TS_BODY, x + UX(34), cy - th / 2, line.w - UX(58) - vw, ui->t->text, e[i].label);
        if (vw > 0)
            draw_line(ui, FONT_REGULAR, TS_SMALL, line.x + line.w - UX(12) - vw, cy - text_h(ui, FONT_REGULAR, TS_SMALL) / 2, vw,
                      ui->t->text3, e[i].value);
    }
    area_end(ui, (float)n * row);
    ui->mo.inert = false;
    ui->layer = 0;
    ui->group = GROUP_PAGE;
    if (chosen) {
        act(ui, chosen);
        ui_need(ui, 0);
    }
}
