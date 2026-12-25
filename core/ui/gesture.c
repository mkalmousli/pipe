// What a finger means once it moves: which part of the interface it takes hold of, how that follows, and what
// letting go decides. A short fast flick counts as much as a long slow pull.
#include <math.h>
#include <stddef.h>

#include "ui.h"

#define HOLD_NS UINT64_C(420000000)
static const PageKind swipe_tabs[] = {PG_HOME, PG_TOPICS, PG_LIBRARY, PG_SETTINGS};   // not search: it would open the keyboard

void buzz(Ui *ui, int kind)
{
    PipeHost *h = ui->host;
    if (h->size >= offsetof(PipeHost, haptic) + sizeof h->haptic && h->haptic)
        h->haptic(h, kind);
}

int tab_beside(const Ui *ui, int step)
{
    PageKind now = page_top(ui)->kind;
    for (int i = 0; i < COUNT(swipe_tabs); i++)
        if (swipe_tabs[i] == now)
            return i + step >= 0 && i + step < COUNT(swipe_tabs) ? (int)swipe_tabs[i + step] : -1;
    return -1;
}

static bool pushed(const Ui *ui)   // something that a push to the right puts away
{
    PageKind k = page_top(ui)->kind;
    return ui->n_pages > 1 && (k == PG_LIST || k == PG_SEARCH || k == PG_QUEUE || (k == PG_SETTINGS && page_top(ui)->tab));
}

static bool scrolls_on(const Ui *ui, float dx)   // a row under the finger still has something on that side
{
    for (int i = ui->n_areas - 1; i >= 0; i--) {
        const Area *a = &ui->areas[i];
        if (a->layer == ui->top_layer && a->horizontal && a->s->max > 0 && inside(a->view, ui->in.down_x, ui->in.down_y))
            return dx < 0 || a->s->pos > 1;
    }
    return false;
}

static Grip meaning(Ui *ui, float dx, float dy)
{
    float x = ui->in.down_x, y = ui->in.down_y;
    bool level = fabsf(dx) > fabsf(dy);
    if (ui->w.boost || ui->in.scrolling)
        return GRIP_NONE;
    if (ui->top_layer)
        return !level && dy > 0 && !ui->wide && ui->menu.kind && ui->menu.scroll.pos <= 1 ? GRIP_SHEET : GRIP_NONE;
    if (watch_shown(ui) && inside(ui->w.rect, x, y) && ui->mo.fold.x < 0.5f) {
        if (level)
            return ui->w.ps.live || ui->w.ps.duration_us <= 0 ? GRIP_NONE : GRIP_SEEK;
        if (ui->immersive && x > ui->W * 0.7f)
            return GRIP_VOLUME;
        return ui->immersive || dy < 0 ? GRIP_PULL : GRIP_FOLD;
    }
    if (ui->w.video && !watch_shown(ui) && inside(mini_bar(ui), x, y))
        return level ? GRIP_SIDE : dy < 0 ? GRIP_FOLD : GRIP_NONE;
    if (!level || watch_shown(ui) || scrolls_on(ui, dx))
        return GRIP_NONE;
    if (pushed(ui) && dx > 0)
        return ui->pages[ui->n_pages - 2]->kind == PG_WATCH ? GRIP_TAB : GRIP_SLIDE;
    return pushed(ui) || page_top(ui)->kind == PG_WATCH || page_top(ui)->kind == PG_SEARCH ? GRIP_NONE : GRIP_TAB;
}

static float fold_way(const Ui *ui)
{
    return fmaxf(UX(120), mini_rect(ui).y - ui->w.rect.y);
}

bool gesture_begin(Ui *ui, float dx, float dy)
{
    Motion *m = &ui->mo;
    Watch *w = &ui->w;
    Grip g = meaning(ui, dx, dy);
    if (!g)
        return false;
    m->grip = g;
    m->armed = m->back = false;
    m->x0 = ui->in.down_x + dx;
    m->y0 = ui->in.down_y + dy;
    ui->in.press = 0;
    switch (g) {
    case GRIP_SLIDE: m->base = m->slide.x; break;
    case GRIP_TAB: m->base = m->tab.x; break;
    case GRIP_SIDE: m->base = m->side.x; break;
    case GRIP_SHEET: m->base = m->sheet.x; break;
    case GRIP_PULL: m->base = m->pull.x; break;
    case GRIP_VOLUME: m->base = ui->store.set.muted ? 0 : ui->store.set.volume; break;
    case GRIP_SEEK:
        m->second_us = w->scrub_us = watch_position(ui);
        w->scrubbing = true;
        break;
    case GRIP_FOLD:
        m->from_card = false;
        m->base = m->fold.x;
        if (!watch_shown(ui)) {
            m->fold = (Spring){1, 0, 1};
            m->base = 1;
            nav_push(ui, page_new(PG_WATCH, ""));
        }
        break;
    case GRIP_NONE: break;
    }
    ui_need(ui, 0);
    return true;
}

// Says once, with a tick under the finger, that letting go here does something.
static void arm(Ui *ui, bool on)
{
    if (on != ui->mo.armed)
        buzz(ui, PIPE_HAPTIC_TICK);
    ui->mo.armed = on;
}

void gesture_move(Ui *ui, float x, float y)
{
    Motion *m = &ui->mo;
    Watch *w = &ui->w;
    float dx = x - m->x0, dy = y - m->y0;
    switch (m->grip) {
    case GRIP_SLIDE:
        m->slide.x = CLAMP(m->base + dx / ui->W, 0.f, 1.f);
        arm(ui, m->slide.x > 0.38f);
        break;
    case GRIP_TAB: {
        bool leads = pushed(ui) ? dx > 0 : tab_beside(ui, dx < 0 ? 1 : -1) >= 0;
        m->tab.x = m->base + dx / ui->W * (leads ? 0.62f : 0.12f);
        arm(ui, leads && fabsf(m->tab.x) > 0.2f);
        break;
    }
    case GRIP_FOLD:
        m->fold.x = CLAMP(m->base + dy / fold_way(ui), 0.f, 1.f);
        arm(ui, m->base < 0.5f ? m->fold.x > 0.36f : m->fold.x < 0.64f);
        break;
    case GRIP_SIDE:
        m->side.x = m->base + dx / ui->W;
        arm(ui, fabsf(m->side.x) > 0.35f);
        break;
    case GRIP_SHEET:
        m->sheet.x = CLAMP(m->base + dy / fmaxf(ui->H * 0.45f, 1), 0.f, 1.f);
        arm(ui, m->sheet.x > 0.35f);
        break;
    case GRIP_PULL:
        m->pull.x = m->base + dy / ui->H * 0.6f;
        if (ui->immersive && m->pull.x < 0)
            m->pull.x *= 0.2f;
        arm(ui, ui->immersive ? m->pull.x > 0.13f : m->pull.x < -0.035f);
        break;
    case GRIP_SEEK: {
        // The width of the window is a minute and a half, or all of a short video.
        double all = (double)w->ps.duration_us, span = fmin(9e7, all);
        w->scrub_us = (i64)CLAMP((double)m->second_us + (double)((ui->mirror ? -dx : dx) / ui->W) * span, 0.0, all);
        w->scrubbing = true;
        break;
    }
    case GRIP_VOLUME: watch_volume(ui, m->base - dy / (ui->H * 0.7f)); break;
    case GRIP_NONE: return;
    }
    ui_need(ui, 0);
}

static bool goes(float x, float v, float limit) { return x + v * 0.16f > limit; }

static void end_tab(Ui *ui, float v)
{
    Motion *m = &ui->mo;
    int dir = m->tab.x < 0 ? 1 : -1;
    if (pushed(ui)) {
        if (goes(m->tab.x, v, 0.2f))
            nav_back(ui, false);
        return;
    }
    int next = tab_beside(ui, dir);
    if (next < 0 || !goes(fabsf(m->tab.x), m->tab.x < 0 ? -v : v, 0.2f))
        return;
    nav_tab(ui, (PageKind)next);
    m->tab.x = (float)dir * 0.34f;   // the new one comes from the other side, as fast as the old one went
}

void gesture_end(Ui *ui, bool cancelled)
{
    Motion *m = &ui->mo;
    Watch *w = &ui->w;
    bool rested = ui->now - ui->in.move_at > 80000000;
    float vx = rested || cancelled ? 0 : ui->in.vx, vy = rested || cancelled ? 0 : ui->in.vy;
    Grip g = m->grip;
    m->grip = GRIP_NONE;
    m->armed = false;
    switch (g) {
    case GRIP_SLIDE:
        m->slide.v = vx / ui->W;
        if (!cancelled && goes(m->slide.x, m->slide.v, 0.38f))
            nav_back(ui, false);
        break;
    case GRIP_TAB:
        m->tab.v = vx / ui->W * 0.6f;
        if (!cancelled)
            end_tab(ui, m->tab.v);
        break;
    case GRIP_FOLD: {
        m->fold.v = vy / fold_way(ui);
        bool small = cancelled ? m->base > 0.5f : goes(m->fold.x, m->fold.v, m->base < 0.5f ? 0.36f : 0.64f);
        if (small && watch_shown(ui))
            nav_back(ui, false);
        break;
    }
    case GRIP_SIDE:
        m->side.v = vx / ui->W;
        m->side.to = cancelled || !goes(fabsf(m->side.x), m->side.x < 0 ? -m->side.v : m->side.v, 0.35f) ? 0
                     : m->side.x < 0                                                                      ? -1
                                                                                                          : 1;
        break;
    case GRIP_SHEET:
        m->sheet.v = vy / (ui->H * 0.45f);
        ui->menu_close = !cancelled && goes(m->sheet.x, m->sheet.v, 0.35f);
        break;
    case GRIP_PULL: {
        float v = vy / ui->H * 0.6f;
        m->pull.v = v;
        if (cancelled)
            break;
        if (!ui->immersive && goes(-m->pull.x, -v, 0.035f))
            watch_immersive(ui, true);
        else if (ui->immersive && goes(m->pull.x, v, 0.13f)) {
            if (w->immersive)
                watch_immersive(ui, false);
            else
                nav_back(ui, false);
        }
        break;
    }
    case GRIP_SEEK:
        w->scrubbing = false;
        if (!cancelled)
            watch_seek(ui, w->scrub_us);
        break;
    case GRIP_VOLUME:
    case GRIP_NONE: break;
    }
    ui->laid_out = false;
    ui_need(ui, 0);
}

void gesture_hold(Ui *ui)
{
    Watch *w = &ui->w;
    const Input *in = &ui->in;
    bool rests = in->down && in->touch && !in->moved && !in->scrolling;
    if (w->boost && !rests) {
        w->boost = false;
        if (w->player.ops)
            w->player.ops->rate(w->player.self, w->rate);
        return;
    }
    if (w->boost || !rests || in->press != ID("surface") || !watch_playing(ui) || w->ps.live)
        return;
    u64 held = ui->now - in->down_at;
    if (held < HOLD_NS) {
        ui_need(ui, HOLD_NS - held);
        return;
    }
    w->boost = true;
    w->controls_until = 0;
    ui->in.press = 0;
    w->player.ops->rate(w->player.self, fmaxf(2, w->rate));
    buzz(ui, PIPE_HAPTIC_FIRM);
}

// Two fingers on the whole screen: apart fills it, together shows everything again.
void gesture_second(Ui *ui, const PipeEvent *e)
{
    Motion *m = &ui->mo;
    if (e->type == PIPE_EV_POINTER_UP || e->type == PIPE_EV_POINTER_CANCEL) {
        m->pinch = 0;
        return;
    }
    if (!ui->immersive || !ui->in.down || !ui->w.video)
        return;
    float apart = hypotf(e->x - ui->in.last_x, e->y - ui->in.last_y);
    if (e->type == PIPE_EV_POINTER_DOWN) {
        m->pinch = fmaxf(apart, 1);
        ui->in.press = 0;
        ui->in.moved = true;
        if (m->grip)
            gesture_end(ui, true);
        return;
    }
    if (m->pinch <= 0)
        return;
    bool fill = apart > m->pinch * 1.12f || (ui->w.fill && apart > m->pinch * 0.89f);
    if (fill != ui->w.fill) {
        ui->w.fill = fill;
        m->pinch = fmaxf(apart, 1);
        buzz(ui, PIPE_HAPTIC_TICK);
        ui_need(ui, 0);
    }
}

// The system's own back gesture shows what it is about to do.
void gesture_back(Ui *ui, const PipeEvent *e)
{
    Motion *m = &ui->mo;
    if (!touch_ui(ui) || m->grip)
        return;
    m->back = e->type == PIPE_EV_BACK_MOVE;
    float x = CLAMP(e->x, 0.f, 1.f), eased = 1 - (1 - x) * (1 - x);
    if (m->back && ui->menu.kind && !ui->wide)
        m->sheet.x = 0.3f * eased;
    else if (m->back && ui->immersive)
        m->pull.x = 0.1f * eased;
    else if (m->back && watch_shown(ui))
        m->fold.x = 0.3f * eased;
    else if (m->back && pushed(ui) && ui->pages[ui->n_pages - 2]->kind != PG_WATCH)
        m->slide.x = 0.24f * eased;
    ui_need(ui, 0);
}
