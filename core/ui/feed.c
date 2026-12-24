// The home feed: no account and no server, so it is mixed here from the subscriptions, from more of what was
// watched lately and from the chosen topics, one item from each in turn.
#include <stdlib.h>

#include "ui.h"

#define PATIENCE_NS UINT64_C(4000000000)
enum { STALE_S = 1800 };

static void add_source(Ui *ui, XKind kind, Str query)
{
    Feed *f = &ui->feed;
    if (f->n == FEED_SOURCES || !query.n)
        return;
    for (int i = 0; i < f->n; i++)
        if (str_eq(f->src[i].query, query))
            return;
    f->src[f->n++] = (FeedSource){.kind = kind, .query = str_dup(&f->arena, query)};
}

void feed_clear(Ui *ui)
{
    Feed *f = &ui->feed;
    for (int i = 0; i < f->n; i++) {
        if (f->src[i].ticket && ui->x)
            extract_cancel(ui->x, f->src[i].ticket);
        items_clear(&f->src[i].items);
    }
    arena_free(&f->arena);
    *f = (Feed){0};
}

static void start(Ui *ui)
{
    feed_clear(ui);
    Feed *f = &ui->feed;
    const Store *s = &ui->store;
    f->started = true;
    f->since = ui->now;
    // Take turns among many subscriptions: another handful each half hour.
    int first = s->subs.n ? (int)(wall_s() / STALE_S % s->subs.n) : 0;
    for (int i = 0; i < MIN(s->subs.n, 5); i++)
        add_source(ui, X_LIST, s->subs.v[(first + i) % s->subs.n]->v.url);
    for (int i = 0; i < MIN(s->history.n, 2); i++)
        add_source(ui, X_SEARCH, s->history.v[i]->v.title);
    for (int i = 0; i < UI_TOPICS; i++)
        if (s->topics & (1u << i))
            add_source(ui, X_SEARCH, topic_query(ui->lang, i));
    for (int i = 0; i < f->n; i++)
        f->src[i].ticket = extract_ask(ui->x, f->src[i].kind, f->src[i].query.p, 0);
}

void feed_restart(Ui *ui)
{
    feed_clear(ui);
    ui->store.feed_at = 0;
}

bool feed_busy(const Ui *ui)
{
    for (int i = 0; i < ui->feed.n; i++)
        if (ui->feed.src[i].ticket)
            return true;
    return false;
}

static void mix(Ui *ui)
{
    Feed *f = &ui->feed;
    Items *out = &ui->store.feed;
    bool any = true, first = !f->fresh;
    if (first)
        for (int i = any = 0; i < f->n; i++)
            any |= f->src[i].items.n > 0;
    if (!any)
        return;
    if (first)
        items_clear(out);
    f->fresh = true;
    while (any) {
        any = false;
        for (int i = 0; i < f->n; i++) {
            Items *from = &f->src[i].items;
            if (!from->n)
                continue;
            any = true;
            Item *it = item_dup(from->v[0]);
            items_remove(from, 0);
            Str key = item_key(&it->v);
            if (out->n >= PAGE_ITEMS || items_find(out, key) >= 0 || store_history(&ui->store, key))
                free(it);
            else
                items_add(out, it);
        }
    }
    ui->store.feed_at = wall_s();
    store_changed(&ui->store);
}

void feed_update(Ui *ui)
{
    Feed *f = &ui->feed;
    Store *s = &ui->store;
    bool material = s->subs.n || s->history.n || s->topics;
    if (!ui->x)
        return;
    if (!f->started) {
        if (material && (!s->feed.n || wall_s() - s->feed_at > STALE_S || s->feed_at > wall_s() + 60))
            start(ui);
        else if (!material && s->feed.n) {
            items_clear(&s->feed);
            store_changed(s);
        }
        return;
    }
    bool busy = feed_busy(ui), late = ui->now - f->since > PATIENCE_NS;
    if (!f->fresh && busy && !late) {
        ui_need(ui, PATIENCE_NS - (ui->now - f->since) + 1000000);
        return;
    }
    // A list somebody is reading is only ever continued, never exchanged.
    if (f->fresh || !s->feed.n || ui->pages[0]->scroll.pos < 1 || !s->feed_at)
        mix(ui);
}

void feed_more(Ui *ui)
{
    Feed *f = &ui->feed;
    if (!ui->x || feed_busy(ui) || ui->store.feed.n >= PAGE_ITEMS)
        return;
    if (!f->started) {
        start(ui);
        f->fresh = true;   // continue the list from the last run
        return;
    }
    for (int i = 0; i < f->n; i++) {
        FeedSource *s = &f->src[i];
        if (!s->done && !s->failed)
            s->ticket = extract_ask(ui->x, s->kind, s->query.p, s->offset);
    }
}

bool feed_result(Ui *ui, XResult *r)
{
    Feed *f = &ui->feed;
    for (int i = 0; i < f->n; i++) {
        FeedSource *s = &f->src[i];
        if (s->ticket != r->ticket)
            continue;
        s->ticket = 0;
        s->failed = r->error != XE_NONE;
        if (r->error)
            f->error = r->error;
        s->done = !r->more || !r->n_items;
        s->offset += r->n_items;
        for (int k = 0; k < r->n_items; k++)
            if (r->items[k].url.n)
                items_add(&s->items, item_new(&r->items[k]));
        return true;
    }
    return false;
}
