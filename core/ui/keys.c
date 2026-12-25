// What each key does. The remote of a TV sends the same keys as a keyboard.
#include <math.h>

#include "ui.h"

#define SCRUB ID("scrub")
#define SECOND ((i64)1000000)

// Where an element will be once the lists around it have come to rest. Somebody who presses quickly aims at that.
static Rect at_rest(const Ui *ui, const Hit *h)
{
    Rect r = h->r;
    for (int i = h->area; i >= 0; i = ui->areas[i].parent) {
        const Area *a = &ui->areas[i];
        if (a->s->mode == SCROLL_EASE)
            *(a->horizontal ? &r.x : &r.y) += roundf(a->s->pos) - a->s->target;
    }
    return r;
}

static bool move_focus(Ui *ui, Dir dir)
{
    // The controls lie over the picture and do not scroll: below a card is never one of them, and above the first is.
    bool over_page = ui->tv && !ui->w.panel && watch_shown(ui) && focus_group(ui) >= GROUP_PAGE && ui->top_layer == 0;
    FocusItem items[MAX_HITS];
    int n = 0;
    bool known = false;
    for (int i = 0; i < ui->n_hits; i++) {
        const Hit *h = &ui->hits[i];
        if (h->layer != ui->top_layer || !(h->flags & HIT_FOCUS))
            continue;
        if (over_page && h->group == GROUP_CONTROLS)
            continue;
        items[n++] = (FocusItem){h->id, at_rest(ui, h), h->group, (h->flags & HIT_ENTRY) != 0};
        known |= h->id == ui->focus;
    }
    bool shown = ui->tv || ui->in.keys;
    ui->in.keys = true;
    if (!known || !shown) {
        // Start at the first thing that is really in sight.
        for (int pass = ui->top_layer ? -1 : 0; pass < 2; pass++)   // a list that opened begins at what is chosen
            for (int i = 0; i < ui->n_hits; i++) {
                const Hit *h = &ui->hits[i];
                if (pass < 0 && !(h->flags & HIT_FIRST))
                    continue;
                if (h->layer == ui->top_layer && (h->flags & HIT_FOCUS) && (pass > 0 || h->group >= GROUP_PAGE) &&
                    inside(h->clip, h->r.x + h->r.w / 2, h->r.y + h->r.h / 2)) {
                    if (known && inside(h->clip, h->r.x, h->r.y) && h->id != ui->focus && ui->focus)
                        continue;
                    focus_set(ui, h->id);
                    return true;
                }
            }
        return false;
    }
    ui->to_results = false;
    if (ui->tv && dir == DIR_RIGHT && focus_group(ui) == GROUP_RAIL) {
        u64 back = page_top(ui)->focus;   // where the viewer was, else the first thing of the page
        for (int i = 0; i < n; i++)
            if (items[i].id == back && items[i].group != GROUP_RAIL) {
                focus_set(ui, back);
                return true;
            }
        ui->focus = 0;
        ui_need(ui, 0);
        return true;
    }
    bool ring = ui->tv && focus_group(ui) == GROUP_KEYS;
    u64 to = ring && dir != DIR_RIGHT ? 0 : focus_move(items, n, ui->focus, dir);
    if (ring && !to)
        to = focus_ring(items, n, ui->focus, dir);
    if (!to && over_page && dir == DIR_UP)
        to = ID("play");
    if (!to)
        return false;
    for (int i = 0; i < n; i++)
        if (items[i].id == to && items[i].group == GROUP_RAIL && focus_group(ui) != GROUP_RAIL)
            page_top(ui)->focus = ui->focus;
    focus_set(ui, to);
    return true;
}

static void tab(Ui *ui, bool backwards)
{
    int at = -1, n = 0, last = -1, prev = -1, next = -1, first = -1;
    for (int i = 0; i < ui->n_hits; i++) {
        const Hit *h = &ui->hits[i];
        if (h->layer != ui->top_layer || !(h->flags & HIT_FOCUS))
            continue;
        if (first < 0)
            first = i;
        if (at >= 0 && next < 0)
            next = i;
        if (h->id == ui->focus && ui->focus) {
            at = i;
            prev = last;
        }
        last = i;
        n++;
    }
    if (!n)
        return;
    int to = backwards ? (prev >= 0 ? prev : last) : (next >= 0 ? next : first);
    ui->in.keys = true;
    focus_set(ui, ui->hits[to].id);
}

static bool scroll_page(Ui *ui, int key)
{
    Page *p = page_top(ui);
    float view = ui->view.h * 0.85f;
    switch (key) {
    case PIPE_KEY_PAGE_DOWN: scroll_wheel(&p->scroll, view); return true;
    case PIPE_KEY_PAGE_UP: scroll_wheel(&p->scroll, -view); return true;
    case PIPE_KEY_HOME: scroll_to(&p->scroll, 0); return true;
    case PIPE_KEY_END: scroll_to(&p->scroll, p->scroll.max); return true;
    default: return false;
    }
}

static void step_rate(Ui *ui, int dir)
{
    static const float steps[] = {0.25f, 0.5f, 0.75f, 1, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3};
    int at = 3;
    for (int i = 0; i < COUNT(steps); i++)
        if (fabsf(steps[i] - ui->w.rate) < 0.01f)
            at = i;
    watch_rate(ui, steps[CLAMP(at + dir, 0, COUNT(steps) - 1)]);
}

// Keys of a remote or a media keyboard: they work wherever the viewer is.
static bool media_key(Ui *ui, int key)
{
    switch (key) {
    case PIPE_KEY_PLAY_PAUSE: watch_pause(ui, !ui->w.paused); return true;
    case PIPE_KEY_PLAY: watch_pause(ui, false); return true;
    case PIPE_KEY_PAUSE:
    case PIPE_KEY_STOP: watch_pause(ui, true); return true;
    case PIPE_KEY_NEXT: watch_play_next(ui); return true;
    case PIPE_KEY_PREV: watch_prev(ui); return true;
    case PIPE_KEY_SHUFFLE: queue_shuffle(ui); return true;
    case PIPE_KEY_CLOSE:
        watch_close(ui);
        if (page_watch(ui))
            nav_tab(ui, nav_root(ui));
        return true;
    case PIPE_KEY_REWIND: watch_jump(ui, -10); return true;
    case PIPE_KEY_FORWARD: watch_jump(ui, 10); return true;
    default: return false;
    }
}

static bool letter_key(Ui *ui, const PipeEvent *e)
{
    Watch *w = &ui->w;
    bool shift = e->mods & PIPE_MOD_SHIFT;
    if (e->key >= '0' && e->key <= '9') {
        if (w->ps.duration_us > 0)
            watch_seek(ui, w->ps.duration_us / 10 * (e->key - '0'));
        return true;
    }
    switch (e->key) {
    case PIPE_KEY_SPACE:
    case 'k': watch_pause(ui, !w->paused); return true;
    case 'j': watch_jump(ui, -10); return true;
    case 'l': watch_jump(ui, 10); return true;
    case 'm': watch_mute(ui, !ui->store.set.muted); return true;
    case 'c': watch_track(ui, w->track >= 0 ? -1 : -2); return true;
    case 'n': watch_play_next(ui); return true;
    case 'f':
        if (!watch_shown(ui))
            open_item(ui, w->video);
        watch_immersive(ui, !w->immersive);
        return true;
    case 'i':
        if (watch_shown(ui))
            nav_back(ui, false);
        else
            open_item(ui, w->video);
        return true;
    case '<': step_rate(ui, -1); return true;
    case '>': step_rate(ui, 1); return true;
    case ',':
    case '.':
        if (shift)
            step_rate(ui, e->key == '.' ? 1 : -1);
        return shift;
    default: return false;
    }
}

// Seconds to jump. An arrow that is held gets faster, so that the end of a film is not a minute away.
static int stride(const Ui *ui)
{
    int held = ui->in.repeats;
    return !ui->tv ? 5 : held < 6 ? 10 : held < 16 ? 30 : 60;
}

// Arrows and OK on the video page.
static bool page_key(Ui *ui, int key)
{
    Watch *w = &ui->w;
    int dir = key == PIPE_KEY_LEFT ? -1 : key == PIPE_KEY_RIGHT ? 1 : 0;
    if (ui->mirror)   // time runs from left to right everywhere
        dir = -dir;
    bool scrub = ui->focus == SCRUB && (ui->tv || ui->in.keys);
    if (dir && scrub) {
        watch_jump(ui, dir * stride(ui));
        return true;
    }
    if (ui->tv) {
        if (controls_up(ui))
            return false;
        if (dir) {
            watch_jump(ui, dir * stride(ui));
            focus_set(ui, SCRUB);
        } else if (key == PIPE_KEY_ENTER) {
            watch_pause(ui, !w->paused);
            focus_set(ui, ID("play"));
        } else if (key == PIPE_KEY_UP || key == PIPE_KEY_DOWN) {
            focus_set(ui, ID("play"));
        } else {
            return false;
        }
        watch_controls(ui);
        return true;
    }
    if (ui->in.keys && !w->immersive)
        return false;
    if (dir) {
        watch_jump(ui, dir * 5);
    } else if (key == PIPE_KEY_UP || key == PIPE_KEY_DOWN) {
        watch_volume(ui, ui->store.set.volume + (key == PIPE_KEY_UP ? 0.05f : -0.05f));
    } else {
        return false;
    }
    watch_controls(ui);
    return true;
}

static bool shortcut(Ui *ui, const PipeEvent *e)
{
    if (e->mods & PIPE_MOD_ALT && e->key == PIPE_KEY_LEFT) {
        nav_back(ui, false);
        return true;
    }
    if (!(e->mods & (PIPE_MOD_CTRL | PIPE_MOD_META)))
        return false;
    if (e->key == 'l' || e->key == 'k' || e->key == 'f') {
        nav_tab(ui, PG_SEARCH);
    } else if (e->key == 'v') {
        Str s = str(ui->host->get_clipboard(ui->host));
        if (looks_like_link(s))
            open_link(ui, s);
    }
    return true;
}

static void escape(Ui *ui, int key)
{
    Watch *w = &ui->w;
    if (ui->menu.kind)
        ui->menu_close = true;
    else if (ui->tv && watch_shown(ui) && w->panel)
        tv_panel(ui, w->panel);
    else if (w->immersive && !ui->tv)
        watch_immersive(ui, false);
    else if (ui->tv && watch_shown(ui) && page_top(ui)->scroll.target > 1)
        focus_set(ui, ID("play"));   // from the text back to the picture; the page follows the focus
    else if (ui->tv && watch_shown(ui) && w->controls_until > ui->now && !w->paused && page_top(ui)->scroll.target < 1)
        w->controls_until = 0;
    else
        nav_back(ui, key == PIPE_KEY_BACK);
}

// Back on a page of the rail: to the letters or the top first, then to the rail, from there out.
static bool tv_back(Ui *ui)
{
    Page *p = page_top(ui);
    int group = focus_group(ui);
    if (p->kind == PG_WATCH || p->kind == PG_LIST || !group || group == GROUP_RAIL)
        return false;
    if (p->kind == PG_SEARCH && group != GROUP_KEYS && ui->key_last) {
        focus_set(ui, ui->key_last);
        return true;
    }
    if (p->scroll.target > UX(160) && p->kind != PG_SEARCH) {   // the first cards can need a little of it
        scroll_to(&p->scroll, 0);
        ui->focus = 0;
        ui_need(ui, 0);
        return true;
    }
    for (int i = 0; i < ui->n_hits; i++)
        if (ui->hits[i].group == GROUP_RAIL && (ui->hits[i].flags & HIT_ENTRY)) {
            p->focus = ui->focus;
            focus_set(ui, ui->hits[i].id);
            return true;
        }
    return false;
}

static const Hit *focused_hit(const Ui *ui)
{
    for (int i = 0; i < ui->n_hits; i++)
        if (ui->hits[i].id == ui->focus && ui->hits[i].layer == ui->top_layer)
            return &ui->hits[i];
    return NULL;
}

static void press(Ui *ui, const Hit *h, bool menu)
{
    *(menu ? &ui->in.menu : &ui->in.clicked) = h->id;
    ui->in.click_x = h->r.x + h->r.w * 0.5f;
    ui->in.click_y = h->r.y + h->r.h * 0.4f;
}

static bool dispatch(Ui *ui, const PipeEvent *e)
{
    int key = e->key;
    ui->in.repeats = e->mods & PIPE_MOD_REPEAT ? ui->in.repeats + 1 : 0;
    if (ui->field.active && field_key(ui, e)) {
        ui->typed_at = ui->tv ? ui->now : 0;
        return true;
    }
    if (tv_key(ui, e))
        return true;
    if (shortcut(ui, e))
        return true;
    if (key == PIPE_KEY_ESCAPE || key == PIPE_KEY_BACK) {
        if (!ui->tv || ui->menu.kind || !tv_back(ui))
            escape(ui, key);
        return true;
    }
    const Hit *h = ui->tv || ui->in.keys ? focused_hit(ui) : NULL;
    if (ui->tv && !ui->w.video && h && (key == PIPE_KEY_PLAY_PAUSE || key == PIPE_KEY_PLAY)) {
        press(ui, h, false);
        return true;
    }
    if (key == PIPE_KEY_F11) {
        ui->host->set_fullscreen(ui->host, !ui->host->is_fullscreen(ui->host));
        return true;
    }
    bool video = ui->w.video && !ui->menu.kind;
    if (ui->w.video && media_key(ui, key)) {
        watch_controls(ui);
        return true;
    }
    if (video && watch_shown(ui) && page_key(ui, key))
        return true;
    if (video && !ui->field.active && letter_key(ui, e)) {
        watch_controls(ui);
        return true;
    }
    if (watch_shown(ui) && ui->tv)
        watch_controls(ui);
    if (h && (h->flags & HIT_ADJUST) && (key == PIPE_KEY_LEFT || key == PIPE_KEY_RIGHT)) {
        ui->in.adjust = h->id;
        ui->in.adjust_dir = key == PIPE_KEY_LEFT ? -1 : 1;
        return true;
    }
    switch (key) {
    case PIPE_KEY_PAGE_UP:
    case PIPE_KEY_PAGE_DOWN:   // the channel keys of a remote: two lines at once
        if (!ui->tv)
            return scroll_page(ui, key);
        move_focus(ui, key == PIPE_KEY_PAGE_UP ? DIR_UP : DIR_DOWN);
        move_focus(ui, key == PIPE_KEY_PAGE_UP ? DIR_UP : DIR_DOWN);
        return true;
    case PIPE_KEY_UP: move_focus(ui, DIR_UP); return true;
    case PIPE_KEY_DOWN:
        if (!move_focus(ui, DIR_DOWN))
            scroll_wheel(&page_top(ui)->scroll, UX(160));
        return true;
    case PIPE_KEY_LEFT: move_focus(ui, DIR_LEFT); return true;
    case PIPE_KEY_RIGHT: move_focus(ui, DIR_RIGHT); return true;
    case PIPE_KEY_TAB: tab(ui, e->mods & PIPE_MOD_SHIFT); return true;
    case PIPE_KEY_ENTER:
    case PIPE_KEY_MENU: {
        if (!h || (e->mods & PIPE_MOD_REPEAT))
            return true;
        bool menu = key == PIPE_KEY_MENU || (e->mods & PIPE_MOD_SHIFT), can = h->flags & HIT_LONG;
        if (ui->tv && can && !menu) {   // few remotes have a menu key: OK held does the same
            press(ui, h, false);
            ui->in.clicked = 0;
            ui->in.ok = h->id;
            ui->in.ok_at = ui->now;
        } else if (!menu || can) {
            press(ui, h, menu);
        }
        return true;
    }
    case PIPE_KEY_SEARCH: nav_tab(ui, PG_SEARCH); return true;
    case '/':
        nav_tab(ui, PG_SEARCH);
        ui->in.swallow_slash = true;
        return true;
    case PIPE_KEY_SPACE: scroll_page(ui, PIPE_KEY_PAGE_DOWN); return true;
    default: return scroll_page(ui, key);
    }
}

bool key_down(Ui *ui, const PipeEvent *e)
{
    bool used = dispatch(ui, e);
    if (used)
        ui->laid_out = false;
    return used;
}
