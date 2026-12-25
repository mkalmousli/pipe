// The stack of pages. Changes are asked for while drawing and done afterwards, so that no page disappears
// while it is being drawn.
#include <stdlib.h>

#include "ui.h"

enum { ASK_COUNT_MAX = PAGE_ITEMS };

Page *page_new(PageKind kind, const char *query)
{
    Page *p = NEW(Page);
    p->kind = kind;
    p->query = xstrdup(query ? query : "");
    return p;
}

void page_free(Page *p)
{
    if (!p)
        return;
    items_clear(&p->items);
    free(p->about);
    free(p->query);
    free(p);
}

Page *page_top(const Ui *ui)
{
    return ui->pages[ui->n_pages - 1];
}

Page *page_watch(const Ui *ui)
{
    for (int i = 0; i < ui->n_pages; i++)
        if (ui->pages[i]->kind == PG_WATCH)
            return ui->pages[i];
    return NULL;
}

PageKind nav_root(const Ui *ui)
{
    PageKind kind = PG_HOME;
    for (int i = 0; i < ui->n_pages; i++)
        if (ui->pages[i]->kind == PG_TOPICS || ui->pages[i]->kind == PG_SEARCH || ui->pages[i]->kind == PG_LIBRARY || ui->pages[i]->kind == PG_SETTINGS)
            kind = ui->pages[i]->kind;
    return kind;
}

static void queue(Ui *ui, NavOp op, PageKind tab, Page *p)
{
    page_free(ui->nav_page);
    ui->nav = op;
    ui->nav_stay = false;
    ui->nav_tab = tab;
    ui->nav_page = p;
    ui->laid_out = false;
    ui_need(ui, 0);
}

void nav_push(Ui *ui, Page *p) { queue(ui, NAV_PUSH, PG_HOME, p); }
void nav_tab(Ui *ui, PageKind kind) { queue(ui, NAV_TAB, kind, NULL); }

void nav_back(Ui *ui, bool hardware)
{
    if (ui->n_pages > 1) {
        queue(ui, NAV_BACK, PG_HOME, NULL);
        return;
    }
    Page *p = page_top(ui);
    if ((p->scroll.mode == SCROLL_EASE ? p->scroll.target : p->scroll.pos) > 1) {
        scroll_to(&p->scroll, 0);
        ui->focus = 0;
        ui_need(ui, 0);
    } else if (hardware) {
        watch_remember(ui);
        ui->host->quit(ui->host);
    }
}

static Page *take_out(Ui *ui, int i)
{
    Page *p = ui->pages[i];
    if (p->ticket && ui->x)
        extract_cancel(ui->x, p->ticket);
    p->ticket = 0;
    ui->n_pages--;
    memmove(ui->pages + i, ui->pages + i + 1, (size_t)(ui->n_pages - i) * sizeof *ui->pages);
    return p;
}

static void forget(Ui *ui, int i) { page_free(take_out(ui, i)); }

static void push(Ui *ui, Page *p)
{
    for (int i = 1; i < ui->n_pages; i++)
        if (p->kind == PG_WATCH && ui->pages[i]->kind == PG_WATCH)
            forget(ui, i--);
    if (ui->n_pages == MAX_PAGES)
        forget(ui, 1);
    ui->pages[ui->n_pages++] = p;
}

static void switch_tab(Ui *ui, PageKind kind)
{
    Page *top = page_top(ui);
    if (top->kind == kind && kind != PG_SEARCH) {
        if (top->scroll.pos < 1 && kind == PG_HOME)
            feed_restart(ui);
        scroll_to(&top->scroll, 0);
        return;
    }
    if (kind != PG_SEARCH)
        while (ui->n_pages > 1)
            forget(ui, ui->n_pages - 1);
    if (kind == PG_SEARCH && top->kind != PG_SEARCH) {
        field_set(&ui->field, S(""));
        Page *p = page_new(PG_SEARCH, "");
        p->tab = ui->store.set.sound_only;
        push(ui, p);
    } else if (kind != PG_SEARCH && kind != PG_HOME) {
        push(ui, page_new(kind, ""));
    }
}

void nav_apply(Ui *ui)
{
    NavOp op = ui->nav;
    if (op == NAV_NONE)
        return;
    Page *before = page_top(ui), *next = ui->nav_page;
    u64 stay = ui->nav_stay ? ui->focus : 0;
    ui->nav_stay = false;
    if (!stay && focus_group(ui) != GROUP_RAIL)
        before->focus = ui->focus;
    if (before->kind == PG_WATCH)
        watch_remember(ui);   // so the library already shows it
    ui->nav = NAV_NONE;
    ui->nav_page = NULL;
    Page *gone = NULL;   // still seen while it leaves
    if (ui->n_pages > 1 && (op == NAV_BACK || (op == NAV_TAB && before->kind == PG_WATCH && ui->nav_tab != PG_SEARCH)))
        gone = take_out(ui, ui->n_pages - 1);
    PageKind was = before->kind;
    if (op == NAV_TAB)
        switch_tab(ui, ui->nav_tab);
    else if (op == NAV_PUSH && next)
        push(ui, next);
    Page *top = page_top(ui);
    if (ui->w.immersive && top->kind != PG_WATCH)
        watch_immersive(ui, false);
    if (top->kind == PG_SEARCH) {
        if (op != NAV_TAB || top != before)
            field_set(&ui->field, str(top->query));
        if (op == NAV_TAB && !ui->tv)   // a TV shows its own letters
            field_activate(ui, true);
    } else {
        field_set(&ui->field, S(""));
    }
    if (top->kind != PG_SEARCH || op != NAV_TAB)
        field_activate(ui, false);
    if (top != before || op != NAV_TAB) {
        ui->focus = top->focus;
        ui->reveal = ui->tv || ui->in.keys;
        ui->ring = (Rect){0};
        ui->ring_t = 0;
        if (touch_ui(ui))
            motion_nav(ui, op, was, gone);
        else
            anim_set(ui, ID("page"), 1), page_free(gone);
        gone = NULL;
        ui->menu_close = ui->menu.kind != MENU_NONE;
        ui->hot = 0;
        ui->in.press = 0;
        ui->in.drag = NULL;
        ui->in.scrolling = false;
        ui->clear_sure = false;
        ui->to_results = false;
        ui->typed_at = 0;
        ui->in.ok = 0;
    }
    page_free(gone);
    if (stay)
        ui->focus = stay;
    // What was registered points into pages that may be gone.
    ui->n_hits = ui->n_areas = 0;
    ui->laid_out = false;
    ui_need(ui, 0);
}

// ---- opening things ----
void open_item(Ui *ui, const Item *it)
{
    if (!it)
        return;
    if (page_top(ui)->kind == PG_SEARCH && page_top(ui)->live)   // it led to something, so it is worth remembering
        store_searched(&ui->store, str(page_top(ui)->query));
    if (it->v.is_list) {
        Page *p = page_new(PG_LIST, it->v.url.p);
        p->about = item_dup(it);
        nav_push(ui, p);
        return;
    }
    if (!ui->w.video || !str_eq(item_key(&ui->w.video->v), item_key(&it->v)))
        watch_open(ui, it);
    if (page_top(ui)->kind == PG_WATCH)
        scroll_to(&page_top(ui)->scroll, 0);
    else
        nav_push(ui, page_new(PG_WATCH, ""));
}

void open_channel(Ui *ui, const XVideo *v)
{
    if (!v->channel_url.n)
        return;
    XVideo c = {.url = v->channel_url, .title = v->channel, .channel = v->channel, .channel_url = v->channel_url,
                .duration_s = -1, .views = -1, .is_list = true};
    Item *it = item_new(&c);
    open_item(ui, it);
    free(it);
}

bool looks_like_link(Str s)
{
    s = str_trim(s);
    if (s.n < 5 || s.n > 4096 || memchr(s.p, ' ', s.n) || memchr(s.p, '\n', s.n))
        return false;
    if (str_starts(s, S("https://")) || str_starts(s, S("http://")))
        return true;
    i64 dot = str_find(s, S(".")), slash = str_find(s, S("/"));
    return dot > 0 && slash > dot + 2;
}

void open_link(Ui *ui, Str link)
{
    link = str_trim(link);
    if (!looks_like_link(link))
        return;
    char *url = str_starts(link, S("http")) ? str_c(&ui->frame, link)
                                            : arena_fmt(&ui->frame, "https://%s", str_c(&ui->frame, link));
    XVideo v = {.url = str(url), .title = str(url), .duration_s = -1, .views = -1};
    Item *it = item_new(&v);
    field_activate(ui, false);
    open_item(ui, it);
    free(it);
}

void page_query(Ui *ui, Page *p, const char *query)
{
    if (p->ticket && ui->x)
        extract_cancel(ui->x, p->ticket);
    p->ticket = 0;
    free(p->query);
    p->query = xstrdup(query);
    items_clear(&p->items);
    p->asked = p->more = false;
    p->error = XE_NONE;
    scroll_to(&p->scroll, 0);
    ui_need(ui, 0);
}

void search_kind(Ui *ui, Page *p, bool songs)
{
    char *query = arena_fmt(&ui->frame, "%s", p->query);
    p->tab = songs;
    page_query(ui, p, query);
}

void live_search(Ui *ui, Page *p, Str words)
{
    page_query(ui, p, str_c(&ui->frame, words));
    p->live = true;
}

void do_search(Ui *ui, Str words)
{
    words = str_trim(words);
    if (!words.n)
        return;
    if (looks_like_link(words)) {
        open_link(ui, words);
        return;
    }
    char *query = str_c(&ui->frame, words);
    store_searched(&ui->store, words);
    Page *top = page_top(ui);
    field_activate(ui, false);
    if (top->kind == PG_SEARCH && ui->tv) {   // the letters stay, so this stays one page however often it is asked
        if (strcmp(top->query, query))
            page_query(ui, top, query);
        else if (top->error)
            page_retry(ui, top);
        top->live = false;
        field_set(&ui->field, str(query));
        ui->typed_at = 0;
        ui->to_results = true;
    } else if (top->kind == PG_SEARCH && !strcmp(top->query, query)) {
        page_retry(ui, top);
    } else if (top->kind == PG_SEARCH && !top->query[0]) {
        free(top->query);
        top->query = xstrdup(query);
        ui->focus = 0;
        field_set(&ui->field, str(top->query));
    } else {
        Page *p = page_new(PG_SEARCH, query);
        p->tab = top->kind == PG_SEARCH ? top->tab : ui->store.set.sound_only;
        nav_push(ui, p);
    }
}

// ---- lists behind an address or a search ----
void page_ask(Ui *ui, Page *p)
{
    if (!ui->x || p->ticket || p->error || !p->query[0] || p->items.n >= ASK_COUNT_MAX || (p->asked && !p->more))
        return;
    p->ticket = extract_ask(ui->x, p->kind == PG_LIST ? X_LIST : p->kind == PG_SEARCH && p->tab ? X_SONGS : X_SEARCH, p->query, p->items.n);
}

void page_retry(Ui *ui, Page *p)
{
    p->error = XE_NONE;
    if (!p->items.n)
        p->asked = p->more = false;
    page_ask(ui, p);
    ui_need(ui, 0);
}

bool page_result(Ui *ui, XResult *r)
{
    for (int i = 0; i < ui->n_pages; i++) {
        Page *p = ui->pages[i];
        if (p->ticket != r->ticket)
            continue;
        p->ticket = 0;
        p->asked = true;
        p->error = r->error == XE_CANCELLED ? XE_NONE : r->error;
        if (r->error) {
            scopy(p->message, sizeof p->message, str_c(&ui->frame, r->message));
            return true;
        }
        int before = p->items.n;
        for (int k = 0; k < r->n_items; k++)
            if (r->items[k].url.n && items_find(&p->items, item_key(&r->items[k])) < 0)
                items_add(&p->items, item_new(&r->items[k]));
        p->more = r->more && p->items.n > before;
        if (p->kind == PG_TOPICS)
            topics_keep(ui, p);
        if (p->kind == PG_LIST && r->video.title.n) {
            XVideo about = r->video;
            about.url = str(p->query);
            about.is_list = true;
            if (!about.thumb.n && p->about)
                about.thumb = p->about->v.thumb;
            Item *it = item_new(&about);
            free(p->about);
            p->about = it;
        }
        return true;
    }
    return false;
}
