// The kept lists and their JSON form.
#include "store.h"

#include <math.h>
#include <stdlib.h>

#include "store_file.h"
#include "strings.h"

void store_init(Store *s)
{
    *s = (Store){.set = {.captions = false, .autoplay = true, .suggest = true, .skip = 2, .votes = true, .size = 1, .load_ms = 3000, .volume = 1}};
}

void store_changed(Store *s)
{
    if (!s->dirty)
        s->dirty_at = now_ns();
    s->dirty = true;
}

static void searches_json(Buf *b, const Store *s)
{
    buf_str(b, "[");
    for (int i = 0; i < s->n_searches; i++) {
        if (i)
            buf_str(b, ",");
        buf_json_str(b, str(s->searches[i]));
    }
    buf_str(b, "]");
}

void store_json(Buf *b, const Store *s)
{
    const Settings *t = &s->set;
    buf_fmt(b, "{\"version\":1,\"settings\":{\"max_height\":%d,\"light\":%s,\"captions\":%s,\"autoplay\":%s,"
               "\"saver\":%s,\"muted\":%s,\"volume\":%d,\"suggest\":",
            t->max_height, t->light ? "true" : "false", t->captions ? "true" : "false",
            t->autoplay ? "true" : "false", t->saver ? "true" : "false", t->muted ? "true" : "false",
            (int)lroundf(t->volume * 1000));
    buf_str(b, t->suggest ? "true" : "false");
    buf_fmt(b, ",\"skip\":%d,\"votes\":%s,\"size\":%d,\"view\":%d,\"sort\":%d,\"load_ms\":%d,\"caption_lang\":", t->skip,
            t->votes ? "true" : "false", t->size, t->view, t->sort, t->load_ms);
    buf_json_str(b, str(t->caption_lang));
    buf_str(b, ",\"language\":");
    buf_json_str(b, str(t->language));
    buf_str(b, ",\"keyboard\":");
    buf_json_str(b, str(t->keyboard));
    buf_str(b, "},\"topics\":[");
    for (int i = 0, any = 0; i < UI_TOPICS; i++)
        if (s->topics & (1u << i)) {
            if (any++)
                buf_str(b, ",");
            buf_json_str(b, str(topic_key(i)));
        }
    buf_str(b, "],\"subscriptions\":");
    items_json(b, &s->subs, STORE_SUBS);
    buf_str(b, ",\"history\":");
    items_json(b, &s->history, STORE_HISTORY);
    buf_str(b, ",\"saved\":");
    items_json(b, &s->saved, STORE_SAVED);
    buf_str(b, ",\"hidden\":");
    items_json(b, &s->hidden, STORE_HIDDEN);
    buf_str(b, ",\"queue\":");
    items_json(b, &s->queue, STORE_QUEUE);
    buf_str(b, ",\"searches\":");
    searches_json(b, s);
    store_lists_json(b, s);
    buf_str(b, ",\"shelf_new\":");
    items_json(b, &s->shelf_new, STORE_SHELF);
    buf_str(b, ",\"shelf_like\":");
    items_json(b, &s->shelf_like, STORE_SHELF);
    buf_str(b, ",\"shelf_title\":");
    buf_json_str(b, str(s->shelf_title));
    buf_fmt(b, ",\"feed_at\":%lld,\"feed\":", (long long)s->feed_at);
    items_json(b, &s->feed, STORE_FEED);
    buf_str(b, "}");
}

void store_shelf_clear(Store *s)
{
    items_clear(&s->shelf_new);
    items_clear(&s->shelf_like);
    free(s->shelf_title);
    s->shelf_title = NULL;
}

static void clear(Store *s)
{
    while (s->n_lists) {
        items_clear(&s->lists[--s->n_lists].items);
        free(s->lists[s->n_lists].name);
    }
    items_clear(&s->subs);
    items_clear(&s->history);
    items_clear(&s->saved);
    items_clear(&s->feed);
    items_clear(&s->hidden);
    items_clear(&s->queue);
    store_shelf_clear(s);
    while (s->n_searches)
        free(s->searches[--s->n_searches]);
}

void store_parse(Store *s, const J *o)
{
    clear(s);
    const J *t = json_get(o, "settings");
    Settings def = {.autoplay = true, .suggest = true, .skip = 2, .votes = true, .size = 1, .load_ms = 3000, .volume = 1}, *set = &s->set;
    *set = def;
    set->max_height = (int)CLAMP(json_int(t, "max_height", 0), 0, 4320);
    set->light = json_bool(t, "light", def.light);
    set->captions = json_bool(t, "captions", def.captions);
    set->autoplay = json_bool(t, "autoplay", def.autoplay);
    set->suggest = json_bool(t, "suggest", def.suggest);
    set->skip = (int)CLAMP(json_int(t, "skip", def.skip), 0, 3);
    set->votes = json_bool(t, "votes", def.votes);
    set->size = (int)CLAMP(json_int(t, "size", def.size), 0, 3);
    set->view = (int)CLAMP(json_int(t, "view", 0), 0, 3);
    set->sort = (int)CLAMP(json_int(t, "sort", 0), 0, 3);
    set->load_ms = (int)CLAMP(json_int(t, "load_ms", def.load_ms), 300, 20000);
    set->saver = json_bool(t, "saver", def.saver);
    set->muted = json_bool(t, "muted", def.muted);
    set->volume = (float)CLAMP(json_int(t, "volume", 1000), 0, 1000) / 1000;
    Arena a = {0};
    scopy(set->caption_lang, sizeof set->caption_lang, str_c(&a, json_str(t, "caption_lang")));
    scopy(set->language, sizeof set->language, str_c(&a, json_str(t, "language")));
    scopy(set->keyboard, sizeof set->keyboard, str_c(&a, json_str(t, "keyboard")));
    s->topics = 0;
    const J *topics = json_get(o, "topics");
    for (const J *e = topics && topics->kind == J_ARR ? topics->child : NULL; e; e = e->next)
        for (int i = 0; i < UI_TOPICS; i++)
            if (e->kind == J_STR && str_eq(e->str, str(topic_key(i))))
                s->topics |= 1u << i;
    items_parse(&s->subs, json_get(o, "subscriptions"), STORE_SUBS);
    items_parse(&s->history, json_get(o, "history"), STORE_HISTORY);
    items_parse(&s->saved, json_get(o, "saved"), STORE_SAVED);
    items_parse(&s->hidden, json_get(o, "hidden"), STORE_HIDDEN);
    items_parse(&s->queue, json_get(o, "queue"), STORE_QUEUE);
    items_parse(&s->feed, json_get(o, "feed"), STORE_FEED);
    store_lists_parse(s, o);
    items_parse(&s->shelf_new, json_get(o, "shelf_new"), STORE_SHELF);
    items_parse(&s->shelf_like, json_get(o, "shelf_like"), STORE_SHELF);
    if (json_str(o, "shelf_title").n)
        s->shelf_title = xstrdup(str_c(&a, json_str(o, "shelf_title")));
    s->feed_at = MAX(json_int(o, "feed_at", 0), 0);
    const J *searches = json_get(o, "searches");
    for (const J *e = searches && searches->kind == J_ARR ? searches->child : NULL;
         e && s->n_searches < STORE_SEARCHES; e = e->next)
        if (e->kind == J_STR && e->str.n && e->str.n < 512)
            s->searches[s->n_searches++] = xstrdup(str_c(&a, e->str));
    arena_free(&a);
}

void store_free(Store *s)
{
    store_file_free(s->file);
    clear(s);
    *s = (Store){0};
}

const Item *store_history(const Store *s, Str key)
{
    int i = items_find(&s->history, key);
    return i < 0 ? NULL : s->history.v[i];
}

void store_watched(Store *s, const Item *it, i64 pos_us)
{
    Item *copy = item_dup(it);
    copy->pos_us = MAX(pos_us, 0);
    copy->at = wall_s();
    items_remove(&s->history, items_find(&s->history, item_key(&it->v)));
    items_insert(&s->history, 0, copy);
    items_trim(&s->history, STORE_HISTORY);
    store_changed(s);
}

static bool same_channel(const XVideo *a, const XVideo *b)
{
    return (a->channel_url.n && str_eq(a->channel_url, b->channel_url)) || (a->channel.n && str_eq(a->channel, b->channel));
}

bool store_hidden(const Store *s, const XVideo *v)
{
    for (int i = 0; i < s->hidden.n; i++) {
        const XVideo *h = &s->hidden.v[i]->v;
        if (h->is_list ? same_channel(h, v) : str_eq(item_key(h), item_key(v)))
            return true;
    }
    return false;
}

void store_hide(Store *s, const XVideo *v, bool channel)
{
    XVideo h = *v;
    if (channel) {
        if (!v->channel_url.n)
            return;
        h = (XVideo){.url = v->channel_url, .title = v->channel, .channel = v->channel, .channel_url = v->channel_url,
                     .duration_s = -1, .views = -1, .is_list = true};
    }
    Item *it = item_new(&h);
    it->at = wall_s();
    items_insert(&s->hidden, 0, it);
    items_trim(&s->hidden, STORE_HIDDEN);
    Items *const lists[] = {&s->feed, &s->shelf_new, &s->shelf_like};
    for (int k = 0; k < COUNT(lists); k++)
        for (int i = lists[k]->n - 1; i >= 0; i--)
            if (store_hidden(s, &lists[k]->v[i]->v))
                items_remove(lists[k], i);
    store_changed(s);
}

void store_unqueue(Store *s, Str key)
{
    int i = items_find(&s->queue, key);
    if (i < 0)
        return;
    items_remove(&s->queue, i);
    store_changed(s);
}

void store_queue(Store *s, const Item *it, bool next)
{
    Item *copy = item_dup(it);
    store_unqueue(s, item_key(&copy->v));
    items_insert(&s->queue, next ? 0 : s->queue.n, copy);
    items_trim(&s->queue, STORE_QUEUE);
    store_changed(s);
}

bool store_toggle_saved(Store *s, const Item *it)
{
    int i = items_find(&s->saved, item_key(&it->v));
    store_changed(s);
    if (i >= 0) {
        items_remove(&s->saved, i);
        return false;
    }
    Item *copy = item_dup(it);
    copy->at = wall_s();
    items_insert(&s->saved, 0, copy);
    items_trim(&s->saved, STORE_SAVED);
    return true;
}

static int find_sub(const Store *s, Str url)
{
    for (int i = 0; url.n && i < s->subs.n; i++)
        if (str_eq(s->subs.v[i]->v.url, url))
            return i;
    return -1;
}

bool store_has_sub(const Store *s, Str channel_url)
{
    return find_sub(s, channel_url) >= 0;
}

bool store_toggle_sub(Store *s, const XVideo *v)
{
    if (!v->channel_url.n)
        return false;
    store_changed(s);
    int i = find_sub(s, v->channel_url);
    if (i >= 0) {
        items_remove(&s->subs, i);
        return false;
    }
    XVideo c = {.url = v->channel_url, .title = v->channel, .channel = v->channel, .channel_url = v->channel_url,
                .thumb = v->thumb, .duration_s = -1, .views = -1, .is_list = true};
    Item *it = item_new(&c);
    it->at = wall_s();
    items_insert(&s->subs, 0, it);
    items_trim(&s->subs, STORE_SUBS);
    return true;
}

void store_search_remove(Store *s, int i)
{
    if (i < 0 || i >= s->n_searches)
        return;
    free(s->searches[i]);
    s->n_searches--;
    memmove(s->searches + i, s->searches + i + 1, (size_t)(s->n_searches - i) * sizeof *s->searches);
    store_changed(s);
}

void store_searched(Store *s, Str text)
{
    text = str_trim(text);
    if (!text.n || text.n >= 512)
        return;
    Arena a = {0};
    char *copy = xstrdup(str_c(&a, text));
    arena_free(&a);
    for (int i = 0; i < s->n_searches; i++)
        if (!strcmp(s->searches[i], copy))
            store_search_remove(s, i--);
    if (s->n_searches == STORE_SEARCHES)
        store_search_remove(s, STORE_SEARCHES - 1);
    memmove(s->searches + 1, s->searches, (size_t)s->n_searches * sizeof *s->searches);
    s->searches[0] = copy;
    s->n_searches++;
    store_changed(s);
}

void store_clear_history(Store *s)
{
    store_shelf_clear(s);
    items_clear(&s->history);
    items_clear(&s->hidden);
    while (s->n_searches)
        free(s->searches[--s->n_searches]);
    store_changed(s);
}
