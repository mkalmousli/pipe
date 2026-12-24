// What moves on a touch screen, and how pages, the open video and the bar are put together while it does.
// Everything is a spring: a finger sets its value, letting go hands over the speed, and a new touch may take hold
// at any moment. At rest exactly one page is drawn, so motion costs nothing when there is none.
#include <math.h>

#include "ui.h"

enum { RISE_NS = 420000000 };

bool spring_step(Spring *s, float dt, float speed)
{
    if (s->x == s->to && s->v == 0)
        return false;
    // Critically damped, solved exactly: any frame length gives the same path.
    float x = s->x - s->to, c = s->v + speed * x, e = expf(-speed * dt);
    s->x = s->to + (x + c * dt) * e;
    s->v = (s->v - speed * c * dt) * e;
    if (fabsf(s->x - s->to) < 0.0012f && fabsf(s->v) < 0.03f) {
        s->x = s->to;
        s->v = 0;
        return false;
    }
    return true;
}

static void leave(Ui *ui, Page *p)
{
    page_free(ui->mo.leaving);
    ui->mo.leaving = p;
}

void motion_free(Ui *ui) { leave(ui, NULL); }

bool motion_rests(const Ui *ui)
{
    const Motion *m = &ui->mo;
    const Spring *all[] = {&m->slide, &m->tab, &m->fold, &m->side, &m->sheet, &m->pull};
    for (int i = 0; i < COUNT(all); i++)
        if (all[i]->x != all[i]->to)
            return false;
    return !m->leaving && m->grip == GRIP_NONE;
}

void motion_step(Ui *ui)
{
    Motion *m = &ui->mo;
    bool shown = watch_shown(ui), slides = m->leaving && m->leaving->kind != PG_WATCH && !shown;
    m->fold.to = shown || !ui->w.video ? 0 : 1;
    m->slide.to = slides ? 1 : 0;
    m->sheet.to = m->closing ? 1 : 0;
    m->tab.to = m->pull.to = 0;
    if (ui->first || !touch_ui(ui)) {
        m->fold = (Spring){m->fold.to, 0, m->fold.to};
        m->slide = m->tab = m->side = m->sheet = m->pull = (Spring){0};
        leave(ui, NULL);
        return;
    }
    const struct { Spring *s; Grip grip; float speed; } all[] = {{&m->slide, GRIP_SLIDE, 21}, {&m->tab, GRIP_TAB, 22},
        {&m->fold, GRIP_FOLD, 19}, {&m->side, GRIP_SIDE, 20}, {&m->sheet, GRIP_SHEET, 24}, {&m->pull, GRIP_PULL, 22}};
    for (int i = 0; i < COUNT(all); i++)
        if (m->grip != all[i].grip && !(m->back && i != 1) && spring_step(all[i].s, ui->dt, all[i].speed))
            ui_need(ui, 0);
    if (m->back || m->grip)
        return;
    if (m->leaving && (slides ? m->slide.x >= 1 : m->fold.x == m->fold.to)) {
        leave(ui, NULL);
        m->slide = (Spring){0};
    }
    if (m->fold.x == 0 && shown)
        m->from_card = false;
    if (m->side.to != 0 && m->side.x == m->side.to) {   // pushed out: enough of this video
        m->side = (Spring){0};
        watch_close(ui);
    }
}

void motion_nav(Ui *ui, NavOp op, PageKind before, Page *gone)
{
    Motion *m = &ui->mo;
    const Page *top = page_top(ui);
    bool to_watch = top->kind == PG_WATCH, was_watch = before == PG_WATCH;
    m->back = false;
    m->pull = (Spring){0};
    if (op == NAV_PUSH && !to_watch && !was_watch) {
        leave(ui, gone);
        m->slide = (Spring){1, 0, 0};
        return;
    }
    leave(ui, gone);
    if (op == NAV_PUSH && to_watch && !was_watch && m->grip != GRIP_FOLD) {
        m->from_card = ui->tick - m->hero_tick <= 2;
        if (m->from_card || m->fold.to == 0)
            m->fold = (Spring){1, 0, 0};
        m->side = (Spring){0};
    }
    if (op == NAV_BACK && to_watch)
        m->slide = (Spring){0};
    if (was_watch)
        m->from_card = false;
    if (op == NAV_TAB && fabsf(m->tab.x) < 0.01f)
        m->tab = (Spring){nav_root(ui) > (before == PG_LIST ? PG_HOME : before) ? 0.1f : -0.1f, 0, 0};
}

float rise(Ui *ui, int i)
{
    u64 age = ui->now - ui->mo.born, late = (u64)MIN(i, 8) * 38000000;
    if (!ui->mo.born || age > late + RISE_NS)
        return 1;
    ui_need(ui, 0);
    float t = age > late ? (float)(age - late) / (float)RISE_NS : 0;
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

// ---- drawing ----
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static Rect mix_rect(Rect a, Rect b, float t)
{
    return (Rect){mix(a.x, b.x, t), mix(a.y, b.y, t), mix(a.w, b.w, t), mix(a.h, b.h, t)};
}

// Pages ask for the top of the stack while they are drawn. This makes `p` the top; returns the height to
// restore.
static int page_as_top(Ui *ui, Page *p)
{
    int was = ui->n_pages;
    for (int i = 0; i < ui->n_pages; i++)
        if (ui->pages[i] == p) {
            ui->n_pages = i + 1;
            return was;
        }
    ui->pages[ui->n_pages++] = p;
    return was;
}

static void draw_page(Ui *ui, Page *p, float dx, float alpha, bool hits)
{
    int was = page_as_top(ui, p);
    bool inert = ui->mo.inert;
    ui->mo.inert = inert || !hits;
    shell_layout(ui);
    gfx_transform(ui->g, 1, roundf(dx), 0);
    if (dx != 0 || ui->mo.leaving || ui->mo.slide.x > 0)
        gfx_rect(ui->g, (Rect){0, 0, ui->W, ui->H}, 0, ui->t->bg);
    float tab = hits ? ui->mo.tab.x : 0;
    ui->fade = alpha * (1 - fminf(1, fabsf(tab) * 2.4f));
    set_alpha(ui, 1);
    gfx_transform(ui->g, 1, roundf(dx + tab * ui->W), 0);
    page_draw[p->kind](ui, p);
    ui->fade = 1;
    set_alpha(ui, 1);
    gfx_transform(ui->g, 1, roundf(dx), 0);
    shell_top(ui);
    gfx_transform(ui->g, 1, 0, 0);
    ui->mo.inert = inert;
    ui->n_pages = was;
}

static void shade(Ui *ui, Rect r, float a)
{
    gfx_rect(ui->g, r, 0, with_alpha(0x000000ff, a));
}

// The page at the bottom of everything: the one on top that is not the video, with a sibling sliding over it.
static void base(Ui *ui)
{
    Motion *m = &ui->mo;
    Page *top = page_top(ui), *under = NULL;
    bool shown = watch_shown(ui);
    Rect all = {0, 0, ui->W, ui->H};
    if (shown) {
        top = m->leaving && m->leaving->kind != PG_WATCH ? m->leaving : ui->n_pages > 1 ? ui->pages[ui->n_pages - 2] : top;
        draw_page(ui, top, 0, 1, false);
        return;
    }
    if (m->leaving && m->leaving->kind != PG_WATCH) {
        under = top;
        top = m->leaving;
    } else if (m->slide.x > 0 && ui->n_pages > 1) {
        under = ui->pages[ui->n_pages - 2];
        if (under->kind == PG_WATCH)
            under = NULL;
    }
    float x = CLAMP(m->slide.x, 0.f, 1.f);
    if (!under) {
        draw_page(ui, top, x * ui->W, 1, true);
        return;
    }
    clip_push(ui, (Rect){0, 0, roundf(x * ui->W), ui->H});   // what the other one covers is not drawn at all
    draw_page(ui, under, (x - 1) * ui->W * 0.26f, 1, under == page_top(ui));
    shade(ui, all, 0.34f * (1 - x));
    clip_pop(ui);
    if (x < 1) {
        float w = UX(18);
        gfx_shadow(ui->g, (Rect){roundf(x * ui->W), -w, ui->W, ui->H + 2 * w}, 0, w, with_alpha(0x000000ff, 0.5f * (1 - x)));
        draw_page(ui, top, x * ui->W, 1, top == page_top(ui));
    }
}

static Page *watch_page_seen(Ui *ui)
{
    return ui->mo.leaving && ui->mo.leaving->kind == PG_WATCH ? ui->mo.leaving : page_watch(ui);
}

static void details(Ui *ui, Page *p, float dy, float alpha, bool hits)
{
    int was = page_as_top(ui, p);
    ui->mo.inert = !hits;
    ui->mo.flying = true;
    shell_layout(ui);
    ui->fade = alpha;
    set_alpha(ui, 1);
    gfx_transform(ui->g, 1, 0, roundf(dy));
    watch_page(ui, p);
    gfx_transform(ui->g, 1, 0, 0);
    ui->fade = 1;
    set_alpha(ui, 1);
    ui->mo.inert = ui->mo.flying = false;
    ui->n_pages = was;
}

// The video between its page and the small player, or between a card and its page.
static void folded(Ui *ui)
{
    Motion *m = &ui->mo;
    Watch *w = &ui->w;
    float f = CLAMP(m->fold.x, 0.f, 1.f), side = m->side.x * ui->W;
    bool shown = watch_shown(ui);
    Page *p = watch_page_seen(ui);
    if (w->rect.w <= 0 && p)
        details(ui, p, 0, 0, false);   // only to learn where the picture will be
    Rect small = m->from_card ? m->hero : mini_rect(ui), bar = m->from_card ? m->hero : mini_bar(ui);
    Rect home = w->rect.w > 0 ? w->rect : small, pic = mix_rect(home, small, f);
    Rect open = {ui->wide ? rail_w(ui) : 0, ui->wide ? 0 : home.y, ui->W, 0};
    open.w -= open.x;
    open.h = ui->H - bar_h(ui) - open.y;
    Rect body = mix_rect(open, bar, f);
    pic.x += side;
    body.x += side;
    float alpha = 1 - fminf(1, fabsf(m->side.x) * 1.1f), radius = UX(m->from_card ? RADIUS_CARD : ui->wide ? 14 : 10) * fminf(1, f * 6);
    if (f < 1)
        shade(ui, (Rect){0, 0, ui->W, ui->H}, 0.55f * (1 - f));
    set_alpha(ui, alpha);
    if (f > 0.5f && !m->from_card)
        gfx_shadow(ui->g, body, radius, UX(18), ui->t->shadow);
    gfx_rect(ui->g, body, radius, mix_color(ui->t->bg, ui->t->surface, f));
    float seen = 1 - f * 2.4f;
    if (seen > 0 && p) {
        clip_push(ui, body);
        details(ui, p, pic.y + pic.h - home.y - home.h, seen * alpha, false);
        clip_pop(ui);
    }
    set_alpha(ui, alpha);
    float info = (f - 0.62f) / 0.38f;
    if (info > 0 && !m->from_card)
        mini_info(ui, body, pic, info * alpha);
    if (!w->video)   // closed by its button just now
        return;
    set_alpha(ui, alpha);
    player_picture(ui, (Rect){roundf(pic.x), roundf(pic.y), roundf(pic.w), roundf(pic.h)}, m->from_card ? radius : UX(7) * f);
    if (!shown && f > 0.9f && w->ps.duration_us > 0) {
        float part = CLAMP((float)((double)watch_position(ui) / (double)w->ps.duration_us), 0.f, 1.f);
        Rect line = {body.x + radius, body.y + body.h - UX(2), (body.w - 2 * radius) * part, UX(2)};
        gfx_rect(ui->g, line, 0, ui->t->accent);
    }
    set_alpha(ui, 1);
}

void stage_draw(Ui *ui)
{
    Motion *m = &ui->mo;
    Page *top = page_top(ui);
    if (top->kind == PG_WATCH && (m->fold.x <= 0 || !ui->w.video)) {
        shell_layout(ui);
        page_draw[PG_WATCH](ui, top);
        shell_top(ui);
    } else {
        base(ui);
        if (ui->w.video)
            folded(ui);
    }
    shell_layout(ui);
    if (!ui->immersive)
        shell_tabs(ui);
    shell_over(ui);
}
