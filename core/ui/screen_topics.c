// Browsing by topic: a coloured tile for each, and below them the videos of the chosen one. The first tile holds what
// is new in the subscriptions. Page.tab says which tile is open: 0 none yet, 1 new, from 2 on the topics.
#include <math.h>

#include "ui.h"

enum { NEW = 1, FIRST = 2 };
static const u64 FRESH_NS = UINT64_C(1800000000000), REST_NS = UINT64_C(450000000);

void topics_free(Ui *ui)
{
    for (int i = 0; i < UI_TOPICS; i++)
        items_clear(&ui->topics[i].items);
}

static void copy(Items *to, const Items *from)
{
    items_clear(to);
    for (int i = 0; i < from->n; i++)
        items_add(to, item_dup(from->v[i]));
}

void topics_keep(Ui *ui, const Page *p)
{
    int i = p->tab - FIRST;
    if (i < 0 || i >= UI_TOPICS)
        return;
    copy(&ui->topics[i].items, &p->items);
    ui->topics[i].at = ui->now;
    ui->topics[i].more = p->more;
}

static void open_topic(Ui *ui, Page *p, int tab)
{
    p->tab = tab;
    int i = tab - FIRST;
    page_query(ui, p, i >= 0 ? str_c(&ui->frame, topic_query(ui->lang, i)) : "");
    p->retry = (Retry){0};
    if (i < 0 || !ui->topics[i].items.n || ui->now - ui->topics[i].at > FRESH_NS)
        return;
    copy(&p->items, &ui->topics[i].items);   // seen a moment ago: at once
    p->asked = true;
    p->more = ui->topics[i].more;
}

// The page opens at what is new, else at a topic that was chosen at the first start.
static void begin(Ui *ui, Page *p)
{
    int tab = p->tab, i = tab - FIRST;
    if (tab == NEW && !ui->store.shelf_new.n)
        tab = 0;
    if (tab && (i < 0 || (i < UI_TOPICS && str_eq(topic_query(ui->lang, i), str(p->query)))))
        return;
    if (!tab || i >= UI_TOPICS) {
        tab = ui->store.shelf_new.n ? NEW : FIRST;
        for (int k = 0; tab == FIRST && ui->store.topics && k < UI_TOPICS; k++)
            if (ui->store.topics & (1u << k))
                tab = FIRST + k;
    }
    open_topic(ui, p, tab);   // also after the language was changed
}

static bool tile(Ui *ui, int tab, Rect r, bool on)
{
    static const Color tones[] = {0xffb84dff, 0xe5486dff, 0x3d8bfdff, 0x5b6cf0ff, 0x2fa866ff, 0xe8743bff, 0xa9793fff, 0x8b52e0ff,
                                  0x4d7fa3ff, 0x1fa3a3ff, 0xc9862bff, 0x2b9fd8ff, 0xe05fa8ff, 0xc23b3bff, 0x3f4fa8ff};
    u64 id = id_at(ID("topic-tile"), (u64)tab);
    u32 st = hit(ui, id, r, HIT_FOCUS | (on ? HIT_ENTRY | HIT_FIRST : 0));
    if (visible(ui, r)) {
        float up = anim(ui, id, st & (HOT | HELD | FOCUSED) ? 1 : 0, 140), sel = anim(ui, id_at(ID("topic-on"), (u64)tab), on ? 1 : 0, 200);
        Color c = tones[(tab - NEW) % COUNT(tones)], ink = mix_color(ui->t->text, 0xffffffff, sel);
        float grow = roundf(UX(3) * up), size = UX(26);
        Rect b = inset(r, -grow, -grow);
        gfx_rect(ui->g, b, UX(16), mix_color(ui->t->surface, c, 0.16f + 0.1f * up));
        if (sel > 0) {   // from its colour into a darker one of the same kind
            Color low = mix_color(c, 0x000000ff, 0.42f);
            gfx_gradient(ui->g, b, UX(16), with_alpha(mix_color(c, 0x000000ff, 0.1f), sel), with_alpha(low, sel));
        }
        float cx = b.x + b.w / 2, th = text_h(ui, FONT_BOLD, TS_SMALL), y = b.y + (b.h - size - th - UX(8)) / 2;
        Icon ic = tab == NEW ? IC_NEW : (Icon)((int)IC_TOPIC + tab - FIRST);
        draw_icon(ui, ic, cx, y + size / 2, size, mix_color(c, 0xffffffff, sel));
        draw_text_mid(ui, FONT_BOLD, TS_SMALL, (Rect){b.x + UX(6), y + size + UX(8), b.w - UX(12), th}, ink,
                      tab == NEW ? T(T_NEW_VIDEOS) : topic_name(ui->lang, tab - FIRST));
    }
    if (st & CLICKED)
        return true;
    if (!ui->tv || on || !(st & FOCUSED))
        return false;
    u64 rests = ui->now - ui->focus_at;   // as in the rail: resting on it opens it
    if (rests >= REST_NS)
        return true;
    ui_need(ui, REST_NS - rests);
    return false;
}

// One line to push along, or all of them below each other where there is a mouse and room.
static float tiles(Ui *ui, Page *p, float x, float y, float w)
{
    bool wraps = ui->wide && !ui->tv;
    float gap = UX(10), tw = UX(ui->tv ? 124 : 112), h = UX(ui->tv ? 88 : 80), from = x, top = y;
    int group = ui->group, first = ui->store.shelf_new.n ? NEW : FIRST, opened = 0;
    bool fresh = p->rows[0].max <= 0;
    if (wraps) {
        int cols = MAX(1, (int)((w + gap) / (tw + gap)));
        tw = floorf((w - gap * (float)(cols - 1)) / (float)cols);
    } else {
        ui->group = GROUP_PAGE + 1;
        x -= area_begin(ui, &p->rows[0], (Rect){ui->view.x, y - UX(8), ui->view.w, h + UX(16)}, true);
        from = x;
    }
    for (int tab = first; tab < FIRST + UI_TOPICS; tab++) {
        if (wraps && x + tw > from + w + 1)
            x = from, y += h + gap;
        if (tile(ui, tab, (Rect){roundf(x), y, tw, h}, p->tab == tab) && p->tab != tab)
            opened = tab;
        x += tw + gap;
    }
    if (!wraps) {
        area_end(ui, x - from - gap + 2 * ui->pad);
        ui->group = group;
        float at = (float)((opened ? opened : p->tab) - first) * (tw + gap);
        if (opened || fresh)   // the open one is in sight, and a bit of its neighbours
            scroll_reveal(&p->rows[0], at, at + tw, ui->view.w - 2 * ui->pad, UX(40));
    }
    if (opened)
        open_topic(ui, p, opened);
    return y + h - top;
}

void topics_page(Ui *ui, Page *p)
{
    Rect v = ui->view;
    begin(ui, p);
    float off = area_begin(ui, &p->scroll, v, false), top = v.y + UX(ui->tv ? 32 : 12) - off, y = top;
    float x = v.x + ui->pad, w = v.w - 2 * ui->pad;
    y += tiles(ui, p, x, y, w) + UX(24);
    bool reached = false;
    if (p->tab == NEW) {
        y += cards_grid(ui, ID("news"), &ui->store.shelf_new, x, y, w, CARD_FEED, false, NULL);
    } else {
        if (!p->asked)
            page_ask(ui, p);
        if (p->items.n) {
            y += cards_grid(ui, id_at(ID("topic-video"), (u64)p->tab), &p->items, x, y, w, 0, p->more && !p->error, &reached);
            if (reached)
                page_ask(ui, p);
        } else if (p->error) {
            Rect r = {x, y, w, fmaxf(v.y + v.h - y, UX(260))};
            if (failure(ui, r, p->error, p->message, &p->retry))
                page_retry(ui, p);
            y += r.h;
        } else if (!p->asked || p->ticket) {
            y += placeholder_grid(ui, x, y, w, 3);
        } else {
            message(ui, (Rect){x, y, w, UX(300)}, IC_SEARCH, T(T_NO_RESULTS), T(T_NO_RESULTS_TEXT), false);
            y += UX(300);
        }
    }
    area_end(ui, y - top + UX(48));
}
