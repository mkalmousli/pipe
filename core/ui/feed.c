// The home feed: what the site suggests beside the videos that were watched gladly, and nothing else. There is no
// account, so taste.c decides what comes first. Only while too little was watched the chosen topics fill it. New
// videos of subscriptions are fetched along and shown on the page of topics.
#include <math.h>
#include <stdlib.h>

#include "taste.h"
#include "ui.h"

#define PATIENCE_NS UINT64_C(4000000000)
enum { STALE_S = 1800 };

static void add_source(Ui *ui, XKind kind, int role, Str query)
{
    Feed *f = &ui->feed;
    if (f->n == FEED_SOURCES || !query.n)
        return;
    for (int i = 0; i < f->n; i++)
        if (str_eq(f->src[i].query, query))
            return;
    f->src[f->n++] = (FeedSource){.kind = kind, .role = role, .query = str_dup(&f->arena, query)};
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

// The most liked of the last videos, best first. Its title finds more of the kind.
static int liked(Ui *ui, const Item **out, int max)
{
    const Items *h = &ui->store.history;
    float like[16];
    int n = 0;
    i64 now = wall_s();
    max = MIN(max, COUNT(like));
    for (int i = 0; i < h->n; i++) {
        float l = taste_like(h->v[i], now);
        if (l < 0.12f || store_hidden(&ui->store, &h->v[i]->v))
            continue;
        int at = n;
        while (at > 0 && like[at - 1] < l)
            at--;
        if (at >= max)
            continue;
        n = MIN(n + 1, max);
        for (int k = n - 1; k > at; k--) {
            like[k] = like[k - 1];
            out[k] = out[k - 1];
        }
        like[at] = l;
        out[at] = h->v[i];
    }
    return n;
}

static Str beside(Ui *ui, const Item *it)
{
    return str(arena_fmt(&ui->frame, "%s\t%s", it->v.url.p, it->v.title.p));
}

static void start(Ui *ui)
{
    feed_clear(ui);
    Feed *f = &ui->feed;
    const Store *s = &ui->store;
    const Taste *taste = taste_new(&ui->frame, s, wall_s());
    f->started = true;
    f->since = ui->now;
    int turn = (int)(wall_s() / 60 % 100000);   // another choice each time
    int best = -1;
    for (int i = 0; i < s->subs.n; i++)
        if (best < 0 || taste_channel(taste, &s->subs.v[i]->v) > taste_channel(taste, &s->subs.v[best]->v))
            best = i;
    if (best >= 0)
        add_source(ui, X_LIST, SRC_SUB, s->subs.v[best]->v.url);
    for (int i = 0; i < MIN(s->subs.n, 3); i++)
        add_source(ui, X_LIST, SRC_SUB, s->subs.v[(turn + i) % s->subs.n]->v.url);
    const Item *seed[8];
    int seeds = liked(ui, seed, COUNT(seed));
    for (int i = 0; i < MIN(seeds, 6); i++)   // begins with another one of the best each time
        add_source(ui, X_RELATED, SRC_SITE, beside(ui, seed[(turn % MIN(seeds, 3) + i) % seeds]));
    for (int i = 0; i < UI_TOPICS && seeds < 3; i++) {
        int topic = (turn + i) % UI_TOPICS;
        if (s->topics & (1u << topic))
            add_source(ui, X_SEARCH, SRC_SITE, topic_query(ui->lang, topic));
    }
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

typedef struct Pick { Item *it; float taste, merit; int src; } Pick;

static bool wanted(const Ui *ui, const Item *it)
{
    return !store_history(&ui->store, item_key(&it->v)) && !store_hidden(&ui->store, &it->v);
}

// How good this one is as the next in the list, after what is there already.
static float worth(const Pick *p, const Items *out, const int *used, bool discover)
{
    float w = p->merit + (discover ? fminf(p->taste, 0) : p->taste) - 0.12f * (float)used[p->src];
    for (int i = MAX(out->n - 8, 0); i < out->n; i++)
        if (p->it->v.channel.n && str_eq(out->v[i]->v.channel, p->it->v.channel))
            w -= i >= out->n - 2 ? 2.5f : 0.9f;
    return w;
}

// What is new in the subscriptions, newest first.
static void news(Ui *ui)
{
    Feed *f = &ui->feed;
    Items *to = &ui->store.shelf_new;
    i64 now = wall_s();
    items_clear(to);
    for (int i = 0; i < f->n; i++) {
        const FeedSource *src = &f->src[i];
        for (int k = 0; src->role == SRC_SUB && k < src->items.n; k++) {
            const Item *it = src->items.v[k];
            i64 days = published_days(it->v.published, now);
            if (!wanted(ui, it) || it->v.is_list || days < 0 || days > 21 || items_find(to, item_key(&it->v)) >= 0)
                continue;
            int at = 0;
            while (at < to->n && published_days(to->v[at]->v.published, now) <= days)
                at++;
            items_insert(to, at, item_dup(it));
        }
    }
    items_trim(to, STORE_SHELF);
}

// Takes everything that arrived and puts the best first, but never one channel or one source in a row. Every sixth
// place goes to something the taste would not have chosen.
static void mix(Ui *ui)
{
    Feed *f = &ui->feed;
    Items *out = &ui->store.feed, old = {0};
    int total = 0, used[FEED_SOURCES] = {0};
    bool site = false;   // else there are only subscriptions, and they are better than nothing
    for (int i = 0; i < f->n; i++) {
        total += f->src[i].items.n;
        site |= f->src[i].role == SRC_SITE;
    }
    if (!total)
        return;
    if (!f->fresh) {
        old = *out;
        *out = (Items){0};
        news(ui);
    }
    f->fresh = true;
    i64 now = wall_s();
    const Taste *taste = taste_new(&ui->frame, &ui->store, now);
    Pick *pick = arena_alloc(&ui->frame, mul_size((size_t)total, sizeof *pick));
    int n = 0;
    for (int i = 0; i < f->n; i++) {
        Items *from = &f->src[i].items;
        if (site && f->src[i].role == SRC_SUB) {
            items_clear(from);
            continue;
        }
        for (int k = 0; k < from->n; k++) {
            const XVideo *v = &from->v[k]->v;
            int twin = 0;
            while (twin < n && !str_eq(item_key(&pick[twin].it->v), item_key(v)))
                twin++;
            if (twin < n) {   // found from two sides: more likely to be right
                pick[twin].merit += 0.5f;
                free(from->v[k]);
                continue;
            }
            int before = items_find(&old, item_key(v));   // seen on top of the last list and not opened
            float taste_of = 0.7f * taste_channel(taste, v) + 1.1f * taste_words(taste, v->title);
            pick[n++] = (Pick){from->v[k], taste_of, video_merit(v, now) - 0.02f * (float)k - (before >= 0 && before < 12 ? 0.8f : 0), i};
        }
        from->n = 0;   // the picks own them now
    }
    while (n) {
        int best = 0;
        float most = -1e9f;
        for (int i = 0; i < n && out->n < PAGE_ITEMS; i++) {
            float w = worth(&pick[i], out, used, out->n % 6 == 5);
            if (w > most) {
                most = w;
                best = i;
            }
        }
        Pick p = pick[best];
        pick[best] = pick[--n];
        if (out->n >= PAGE_ITEMS || items_find(out, item_key(&p.it->v)) >= 0 || !wanted(ui, p.it)) {
            free(p.it);
        } else {
            used[p.src]++;
            items_add(out, p.it);
        }
    }
    items_clear(&old);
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
            items_clear(&s->shelf_new);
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
