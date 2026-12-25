// Pointer, touch and wheel, and the register of everything that can be hit.
#include <math.h>

#include "ui.h"

#define LONG_PRESS_NS UINT64_C(450000000)

static Rect hit_clip(const Ui *ui)
{
    return ui->n_clips ? ui->clips[ui->n_clips - 1] : (Rect){0, 0, ui->W, ui->H};
}

u32 hit(Ui *ui, u64 id, Rect r, u32 flags)
{
    if (ui->mo.inert)
        return 0;
    r = as_laid_out(ui, r);
    Rect clip = hit_clip(ui);
    if (ui->n_hits < MAX_HITS)
        ui->hits[ui->n_hits++] = (Hit){id, r, clip, flags, ui->group, ui->layer, ui->area};
    u32 out = 0;
    if (ui->hot == id && !ui->in.touch)
        out |= HOT;
    if (ui->in.down && ui->in.press == id && !ui->in.scrolling)
        out |= HELD;
    if (ui->in.clicked == id) {
        ui->in.clicked = 0;
        out |= CLICKED;
    }
    if (ui->in.menu == id) {
        ui->in.menu = 0;
        out |= MENU;
    }
    if (ui->focus == id && (flags & HIT_FOCUS)) {
        if (ui->tv || ui->in.keys)
            out |= FOCUSED;
        if (ui->reveal)
            for (int i = ui->area; i >= 0; i = ui->areas[i].parent) {
                Area *a = &ui->areas[i];
                float at = a->horizontal ? r.x - a->view.x : r.y - a->view.y;
                float size = a->horizontal ? r.w : r.h, view = a->horizontal ? a->view.w : a->view.h;
                float shown = roundf(a->s->pos);
                scroll_reveal(a->s, at + shown, at + shown + size, view, a->horizontal ? UX(56) : UX(ui->tv ? 96 : 72));
                if (a->s->mode != SCROLL_REST)
                    ui_need(ui, 0);
            }
    }
    return out;
}

float area_begin(Ui *ui, Scroll *s, Rect view, bool horizontal)
{
    if (ui->mo.inert) {
        clip_push(ui, view);
        return roundf(s->pos);
    }
    if (scroll_step(s, ui->dt))
        ui_need(ui, 0);
    clip_push(ui, view);
    if (ui->n_areas < MAX_AREAS) {
        ui->areas[ui->n_areas] = (Area){s, view, horizontal, ui->area, ui->layer};
        ui->area = ui->n_areas++;
    }
    return roundf(s->pos);
}

void area_end(Ui *ui, float content)
{
    if (ui->mo.inert) {
        clip_pop(ui);
        return;
    }
    if (ui->area < 0)
        return;
    Area *a = &ui->areas[ui->area];
    scroll_extent(a->s, content, a->horizontal ? a->view.w : a->view.h);
    if (a->s->mode == SCROLL_EASE || a->s->mode == SCROLL_FLING)
        ui_need(ui, 0);
    ui->area = a->parent;
    clip_pop(ui);
}

int focus_group(const Ui *ui)
{
    for (int i = 0; ui->focus && i < ui->n_hits; i++)
        if (ui->hits[i].id == ui->focus)
            return ui->hits[i].group;
    return 0;
}

static const Hit *top_hit(const Ui *ui, float x, float y)
{
    for (int i = ui->n_hits - 1; i >= 0; i--) {
        const Hit *h = &ui->hits[i];
        if (h->layer == ui->top_layer && inside(h->r, x, y) && inside(h->clip, x, y))
            return h;
    }
    return NULL;
}

static const Hit *find_hit(const Ui *ui, u64 id)
{
    for (int i = 0; id && i < ui->n_hits; i++)
        if (ui->hits[i].id == id && ui->hits[i].layer == ui->top_layer)
            return &ui->hits[i];
    return NULL;
}

// The innermost scrolling area of this axis at a point that has something to scroll.
static Area *area_at(Ui *ui, float x, float y, bool horizontal)
{
    for (int i = ui->n_areas - 1; i >= 0; i--) {
        Area *a = &ui->areas[i];
        if (a->layer == ui->top_layer && a->horizontal == horizontal && inside(a->view, x, y) &&
            (a->s->max > 0 || a->s->mode != SCROLL_REST))
            return a;
    }
    return NULL;
}

static Area *dragged(Ui *ui)
{
    for (int i = 0; i < ui->n_areas; i++)
        if (ui->areas[i].s == ui->in.drag)
            return &ui->areas[i];
    return NULL;
}

void focus_set(Ui *ui, u64 id)
{
    if (id != ui->focus) {
        ui->ring_from = ui->ring;
        ui->ring_t = ui->ring.w > 0 ? 1 : 0;
        ui->focus_at = ui->now;
    }
    ui->focus = id;
    ui->reveal = true;
}

static void pointer_down(Ui *ui, const PipeEvent *e)
{
    Input *in = &ui->in;
    const Hit *h = top_hit(ui, e->x, e->y);
    in->keys = false;
    if (ui->top_layer && !h) {
        ui->menu_close = true;
        return;
    }
    if (ui->field.active && !(h && (h->flags & HIT_QUIET)))
        field_activate(ui, false);
    if (e->button == 2) {
        if (h && (h->flags & HIT_LONG)) {
            in->menu = h->id;
            in->click_x = e->x;
            in->click_y = e->y;
            ui->laid_out = false;
        }
        return;
    }
    if (e->button)
        return;
    in->down = true;
    in->moved = in->scrolling = in->stopped = false;
    in->down_x = in->last_x = e->x;
    in->down_y = in->last_y = e->y;
    in->down_at = in->move_at = ui->now;
    in->vx = in->vy = 0;
    in->press = h ? h->id : 0;
    in->drag = NULL;
    for (int axis = 0; axis < 2 && in->touch; axis++) {
        Area *a = area_at(ui, e->x, e->y, axis);
        if (a && (a->s->mode == SCROLL_FLING || a->s->mode == SCROLL_EASE)) {
            scroll_grab(a->s);
            in->drag = a->s;
            in->drag_x = axis;
            in->scrolling = in->stopped = true;
            in->press = 0;
        }
    }
}

static void pointer_move(Ui *ui, const PipeEvent *e)
{
    Input *in = &ui->in;
    if (!in->down)
        return;
    float dx = e->x - in->down_x, dy = e->y - in->down_y;
    if (!in->moved && hypotf(dx, dy) > UX(in->touch ? 9 : 4)) {
        in->moved = true;
        const Hit *h = find_hit(ui, in->press);
        if (in->touch && !in->scrolling && !(h && (h->flags & HIT_GRAB)) && !gesture_begin(ui, dx, dy)) {
            bool level = fabsf(dx) > fabsf(dy);
            Area *a = area_at(ui, in->down_x, in->down_y, level);
            in->press = 0;
            if (a) {
                scroll_grab(a->s);
                in->drag = a->s;
                in->drag_x = level;
                in->scrolling = true;
            }
        }
    }
    if (in->scrolling && in->moved) {
        Area *a = dragged(ui);
        float step = in->drag_x ? in->last_x - e->x : in->last_y - e->y;
        if (a)
            scroll_drag(a->s, step, in->drag_x ? a->view.w : a->view.h);
    }
    if (in->moved) {
        // Several moves share one frame: spread their distance over the time since the last frame that had one.
        float per_s = 1e9f / (float)MAX(ui->now - in->move_at, UINT64_C(4000000));
        in->vx = in->vx * 0.4f + 0.6f * per_s * (e->x - in->last_x);
        in->vy = in->vy * 0.4f + 0.6f * per_s * (e->y - in->last_y);
        in->move_at = ui->now;
    }
    if (ui->mo.grip)
        gesture_move(ui, e->x, e->y);
    in->last_x = e->x;
    in->last_y = e->y;
}

static void pointer_up(Ui *ui, const PipeEvent *e, bool cancelled)
{
    Input *in = &ui->in;
    if (!in->down || e->button)
        return;
    in->down = false;
    if (ui->mo.grip) {
        gesture_end(ui, cancelled);
    } else if (in->scrolling) {
        Area *a = dragged(ui);
        bool held = ui->now - in->move_at > 80000000 || !in->moved;
        Page *top = page_top(ui);
        if (a && a->s == &top->scroll && top->kind == PG_HOME && a->s->pos < -UX(PULL_FAR) && !cancelled) {
            ui->mo.refreshing = true;
            feed_restart(ui);
        }
        if (a)
            scroll_release(a->s, held || cancelled ? 0 : in->drag_x ? -in->vx : -in->vy);
        in->scrolling = false;
    } else if (!cancelled && in->press) {
        const Hit *h = top_hit(ui, e->x, e->y);
        if (h && h->id == in->press && !(h->flags & HIT_BLOCK)) {
            in->clicked = in->press;
            in->click_x = e->x;
            in->click_y = e->y;
            ui->laid_out = false;
        }
    }
    in->press = 0;
    in->drag = NULL;
}

static void wheel(Ui *ui, const PipeEvent *e)
{
    float dx = e->dx, dy = e->dy;
    if (e->mods & PIPE_MOD_SHIFT && !dx) {
        dx = dy;
        dy = 0;
    }
    bool level = fabsf(dx) > fabsf(dy);
    Area *a = area_at(ui, e->x, e->y, level);
    if (a)
        scroll_wheel(a->s, level ? dx : dy);
}

static PipeEvent mirrored(const Ui *ui, const PipeEvent *e)
{
    PipeEvent m = *e;
    if (e->x >= 0 && e->type != PIPE_EV_BACK_MOVE)
        m.x = ui->W - e->x;
    m.dx = -e->dx;
    if (e->type == PIPE_EV_KEY_DOWN || e->type == PIPE_EV_KEY_UP)
        m.key = e->key == PIPE_KEY_LEFT ? PIPE_KEY_RIGHT : e->key == PIPE_KEY_RIGHT ? PIPE_KEY_LEFT : e->key;
    return m;
}

void input_event(Ui *ui, const PipeEvent *e)
{
    PipeEvent turned;
    if (ui->mirror) {
        turned = mirrored(ui, e);
        e = &turned;
    }
    Input *in = &ui->in;
    bool pointer = e->type >= PIPE_EV_POINTER_DOWN && e->type <= PIPE_EV_POINTER_CANCEL;
    if (pointer && e->touch && e->pointer == 1 && in->down) {
        gesture_second(ui, e);
        return;
    }
    if (pointer) {
        if (e->pointer != 0 && !(e->type == PIPE_EV_POINTER_DOWN && !in->down))
            return;   // only the first finger drives the interface
        in->touch = e->touch != 0;
    }
    if (pointer || e->type == PIPE_EV_WHEEL) {
        in->x = e->x;
        in->y = e->y;
    }
    switch (e->type) {
    case PIPE_EV_POINTER_DOWN: pointer_down(ui, e); break;
    case PIPE_EV_POINTER_MOVE: pointer_move(ui, e); break;
    case PIPE_EV_POINTER_UP: pointer_up(ui, e, false); break;
    case PIPE_EV_POINTER_CANCEL:
        pointer_up(ui, e, true);
        in->x = -1;
        break;
    case PIPE_EV_WHEEL: wheel(ui, e); break;
    case PIPE_EV_KEY_DOWN: key_down(ui, e); break;
    case PIPE_EV_KEY_UP:
        if (e->key == PIPE_KEY_ENTER && in->ok) {
            if (in->ok == ui->focus)
                in->clicked = in->ok;
            in->ok = 0;
            ui->laid_out = false;
        }
        break;
    case PIPE_EV_TEXT:
        if (ui->tv && page_top(ui)->kind == PG_SEARCH)
            ui->typed_at = ui->now;
        if ((ui->field.active || (ui->tv && page_top(ui)->kind == PG_SEARCH)) && e->text && !(in->swallow_slash && !strcmp(e->text, "/")))
            field_insert(&ui->field, str(e->text));
        in->swallow_slash = false;
        break;
    case PIPE_EV_BLUR:
        in->x = -1;
        break;
    case PIPE_EV_OPEN_URL:
        if (e->text) {
            open_link(ui, str(e->text));
            ui->laid_out = false;
        }
        break;
    case PIPE_EV_SEEK:
        if (ui->w.video)
            watch_seek(ui, (i64)((double)CLAMP(e->x, 0.f, 1e7f) * 1e6));
        break;
    case PIPE_EV_SUSPEND:
        ui->hidden = true;
        watch_quality(ui, ui->w.max_height);
        watch_remember(ui);
        break;
    case PIPE_EV_RESUME:
        ui->hidden = false;
        watch_quality(ui, ui->w.max_height);
        if (ui->up)
            update_check_now(ui->up);
        break;
    case PIPE_EV_BACK_MOVE:
    case PIPE_EV_BACK_CANCEL: gesture_back(ui, e); break;
    default: break;
    }
    if (pointer && !e->touch && watch_shown(ui))   // a tap decides for itself
        watch_controls(ui);
}

void input_begin(Ui *ui)
{
    Input *in = &ui->in;
    if (in->down && in->touch && !in->moved && !in->scrolling && in->press && ui->laid_out) {
        const Hit *h = find_hit(ui, in->press);
        if (h && (h->flags & HIT_LONG)) {
            u64 held = ui->now - in->down_at;
            if (held >= LONG_PRESS_NS) {
                in->menu = in->press;
                in->press = 0;
                buzz(ui, PIPE_HAPTIC_FIRM);
                in->click_x = in->down_x;
                in->click_y = in->down_y;
            } else {
                ui_need(ui, LONG_PRESS_NS - held);
            }
        }
    }
    if (in->ok && ui->laid_out) {
        u64 held = ui->now - in->ok_at;
        if (in->ok != ui->focus) {
            in->ok = 0;
        } else if (held >= LONG_PRESS_NS) {
            in->menu = in->ok;
            in->ok = 0;
        } else {
            ui_need(ui, LONG_PRESS_NS - held);
        }
    }
    gesture_hold(ui);
    ui->n_hits = ui->n_areas = ui->n_clips = 0;
    ui->area = -1;
    ui->layer = 0;
    ui->group = GROUP_PAGE;
}

static void draw_ring(Ui *ui, const Hit *h)
{
    Rect to = inset(h->r, -UX(6), -UX(6));
    if (ui->ring_t > 0) {
        ui->ring_t *= expf(-ui->dt * 26);
        if (ui->ring_t < 0.01f)
            ui->ring_t = 0;
        else
            ui_need(ui, 0);
    }
    float t = ui->ring_t;
    Rect a = ui->ring_from;
    Rect r = {to.x + (a.x - to.x) * t, to.y + (a.y - to.y) * t, to.w + (a.w - to.w) * t, to.h + (a.h - to.h) * t};
    ui->ring = r;
    if (h->flags & HIT_NO_RING)
        return;
    clip_push(ui, inset(h->clip, -UX(8), -UX(8)));
    float radius = fminf(r.h / 2, UX(RADIUS_CARD + 6));   // white on a TV: seen from afar, also around something red
    gfx_border(ui->g, r, radius, UX(ui->tv ? 3 : 2.5f), ui->tv && ui->t->text >> 24 > 128 ? ui->t->text : ui->t->accent);
    clip_pop(ui);
}

void input_end(Ui *ui)
{
    ui->top_layer = 0;
    for (int i = 0; i < ui->n_hits; i++)
        ui->top_layer = MAX(ui->top_layer, ui->hits[i].layer);
    const Hit *focused = NULL, *first = NULL, *entry = NULL;
    for (int i = 0; i < ui->n_hits; i++) {
        const Hit *h = &ui->hits[i];
        if (h->layer != ui->top_layer || !(h->flags & HIT_FOCUS))
            continue;
        if (h->id == ui->focus)
            focused = h;
        if (!entry && (h->flags & HIT_FIRST))
            entry = h;
        if (!first && h->group >= GROUP_PAGE)
            first = h;
    }
    bool keys = ui->tv || ui->in.keys;
    ui->reveal = false;
    if (!focused && keys && !ui->field.active && (!ui->focus || ui->tv) && (entry || first)) {
        focus_set(ui, (entry ? entry : first)->id);
        ui->ring_t = 0;
        ui_need(ui, 0);
    }
    if (focused && keys && !ui->field.active)
        draw_ring(ui, focused);
    else
        ui->ring = (Rect){0};
    const Hit *h = ui->in.x < 0 || ui->in.touch ? NULL : top_hit(ui, ui->in.x, ui->in.y);
    u64 hot = h ? h->id : 0;
    if (hot != ui->hot)
        ui_need(ui, 0);
    ui->hot = hot;
    // A click for something that is not there any more is dropped.
    ui->in.clicked = ui->in.menu = ui->in.adjust = 0;
    ui->laid_out = true;
}
