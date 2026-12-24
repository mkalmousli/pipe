// What the home page prefers, the queue, hiding, chapters and the sleep timer, without a window.
#include "fakes/fake_extract.c"
#include "fakes/fake_http.c"
#include "fakes/fake_player.c"
#include "fakes/fake_update.c"
#include "../core/ui/taste.h"
#include "../core/ui/ui.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>

static i64 now;

static Item *made(const char *id, const char *title, const char *channel, int part, int days)
{
    XVideo v = {.id = str(id), .url = str(id), .title = str(title), .channel = str(channel), .channel_url = str(channel),
                .duration_s = 1000, .views = 50000};
    Item *it = item_new(&v);
    it->pos_us = (i64)part * 10 * 1000000;
    it->at = now - (i64)days * 86400;
    return it;
}

static float score(const Taste *t, const char *title, const char *channel)
{
    XVideo v = {.title = str(title), .channel = str(channel)};
    return 0.7f * taste_channel(t, &v) + 1.1f * taste_words(t, v.title);
}

static void learning(void)
{
    Store s;
    store_init(&s);
    items_add(&s.history, made("a", "Baking sourdough bread at home", "Oven", 95, 1));
    items_add(&s.history, made("b", "Sourdough for the patient", "Oven", 100, 3));
    items_add(&s.history, made("c", "Ten celebrity scandals", "Gossip", 2, 1));
    items_add(&s.history, made("d", "خبز البيت", "مطبخ", 90, 2));
    items_add(&s.history, made("e", "東京の電車", "駅", 90, 2));
    Arena a = {0};
    const Taste *t = taste_new(&a, &s, now);
    assert(score(t, "Sourdough mistakes", "Somebody") > 0.3f);
    assert(score(t, "A new oven", "Oven") > score(t, "A new oven", "Somebody") + 0.5f);
    assert(score(t, "More scandals", "Gossip") < -0.2f);
    assert(score(t, "وصفة خبز", "x") > 0.2f && score(t, "東京の夜", "x") > 0.1f);
    assert(score(t, "The and with official video", "x") == 0 && score(t, "", "") == 0);
    store_hide(&s, &s.history.v[0]->v, true);
    assert(store_hidden(&s, &s.history.v[1]->v) && !store_hidden(&s, &s.history.v[2]->v));
    Arena b = {0};
    assert(taste_channel(taste_new(&b, &s, now), &s.history.v[0]->v) < taste_channel(t, &s.history.v[0]->v));
    // An old liking fades, a long film that was begun is still a liking.
    Item *old = made("o", "x", "y", 100, 200), *film = made("f", "x", "y", 5, 0);
    film->v.duration_s = 9000;
    film->pos_us = 600 * 1000000ll;
    assert(taste_like(old, now) < 0.3f && taste_like(film, now) >= 0.5f);
    free(old);
    free(film);
    // More words than the table holds.
    for (int i = 0; i < 3000; i++) {
        char id[24], title[200];
        snprintf(id, sizeof id, "n%d", i);
        snprintf(title, sizeof title, "wa%d wb%d wc%d wd%d we%d wf%d wg%d", i, i, i, i, i, i, i);
        items_add(&s.history, made(id, title, id, 90, 0));
    }
    assert(score(taste_new(&b, &s, now), "Sourdough", "x") > 0);
    store_free(&s);
    arena_free(&a);
    arena_free(&b);
}

static void ages(void)
{
    assert(published_days(S("3 days ago"), now) == 3 && published_days(S("1 year ago"), now) == 365);
    assert(published_days(S("5 hours ago"), now) == 0 && published_days(S("1970-01-11"), 86400 * 30) == 20);
    assert(published_days(S(""), now) == -1 && published_days(S("soon"), now) == -1 && published_days(S("99-9999-99"), now) == -1);
    XVideo fresh = {.published = S("1 day ago"), .views = 1000, .duration_s = 300}, stale = fresh;
    stale.published = S("8 years ago");
    assert(video_merit(&fresh, now) > video_merit(&stale, now));
}

static void queueing(void)
{
    Store s;
    store_init(&s);
    Item *a = made("a", "A", "c", 0, 0), *b = made("b", "B", "c", 0, 0), *c = made("c", "C", "c", 0, 0);
    store_queue(&s, a, false);
    store_queue(&s, b, false);
    store_queue(&s, c, true);
    store_queue(&s, b, true);   // moves, is not there twice
    assert(s.queue.n == 3 && str_eq(s.queue.v[0]->v.id, S("b")) && str_eq(s.queue.v[1]->v.id, S("c")));
    store_queue(&s, s.queue.v[2], true);   // one of its own
    assert(s.queue.n == 3 && str_eq(s.queue.v[0]->v.id, S("a")));
    Buf j = {0};
    store_json(&j, &s);
    Store again;
    store_init(&again);
    Arena m = {0};
    store_parse(&again, json_parse(&m, (Str){j.p, j.n}));
    assert(again.queue.n == 3 && str_eq(again.queue.v[2]->v.id, S("c")));
    store_unqueue(&again, S("c"));
    store_unqueue(&again, S("nobody"));
    assert(again.queue.n == 2);
    buf_free(&j);
    arena_free(&m);
    store_free(&s);
    store_free(&again);
    free(a);
    free(b);
    free(c);
}

int main(void)
{
    now = wall_s();
    learning();
    ages();
    queueing();
    puts("ok");
    return 0;
}
