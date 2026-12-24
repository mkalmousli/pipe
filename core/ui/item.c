// Items: one block per video, bounded lists, JSON both ways.
#include "item.h"

#include <stdlib.h>

enum { TEXT_MAX = 600, URL_MAX = 4096 };

// Cuts text at a UTF-8 boundary; an address that is too long is useless, so it is dropped instead.
static size_t bounded(Str s, bool url)
{
    size_t max = url ? URL_MAX : TEXT_MAX;
    if (!s.p)
        return 0;
    const char *zero = memchr(s.p, 0, s.n);
    size_t n = zero ? (size_t)(zero - s.p) : s.n;
    if (n <= max)
        return n;
    if (url)
        return 0;
    n = max;
    while (n && ((u8)s.p[n] & 0xc0) == 0x80)
        n--;
    return n;
}

Item *item_new(const XVideo *v)
{
    const Str in[] = {v->id, v->url, v->title, v->channel, v->channel_url, v->thumb, v->published};
    const bool url[] = {false, true, false, false, true, true, false};
    size_t len[COUNT(in)], total = sizeof(Item);
    for (int i = 0; i < COUNT(in); i++) {
        len[i] = bounded(in[i], url[i]);
        total += len[i] + 1;
    }
    Item *it = xalloc(total);
    char *p = (char *)(it + 1);
    it->v = *v;
    Str *out[] = {&it->v.id, &it->v.url, &it->v.title, &it->v.channel, &it->v.channel_url, &it->v.thumb,
                  &it->v.published};
    for (int i = 0; i < COUNT(in); i++) {
        if (len[i])
            memcpy(p, in[i].p, len[i]);
        *out[i] = (Str){p, len[i]};
        p += len[i] + 1;
    }
    return it;
}

Item *item_dup(const Item *it)
{
    Item *copy = item_new(&it->v);
    copy->pos_us = it->pos_us;
    copy->at = it->at;
    return copy;
}

Str item_key(const XVideo *v)
{
    return v->id.n ? v->id : v->url;
}

static void field(Buf *b, const char *key, Str s)
{
    if (!s.n)
        return;
    buf_fmt(b, ",\"%s\":", key);
    buf_json_str(b, s);
}

void item_json(Buf *b, const Item *it)
{
    const XVideo *v = &it->v;
    buf_str(b, "{\"url\":");
    buf_json_str(b, v->url);
    field(b, "id", v->id);
    field(b, "title", v->title);
    field(b, "channel", v->channel);
    field(b, "channel_url", v->channel_url);
    field(b, "thumb", v->thumb);
    field(b, "published", v->published);
    if (v->duration_s >= 0)
        buf_fmt(b, ",\"duration\":%lld", (long long)v->duration_s);
    if (v->views >= 0)
        buf_fmt(b, ",\"views\":%lld", (long long)v->views);
    if (v->live)
        buf_str(b, ",\"live\":true");
    if (v->is_list)
        buf_str(b, ",\"is_list\":true");
    if (it->pos_us > 0)
        buf_fmt(b, ",\"pos\":%lld", (long long)it->pos_us);
    if (it->at > 0)
        buf_fmt(b, ",\"at\":%lld", (long long)it->at);
    buf_str(b, "}");
}

Item *item_parse(const J *o)
{
    XVideo v = {
        .id = json_str(o, "id"), .url = json_str(o, "url"), .title = json_str(o, "title"),
        .channel = json_str(o, "channel"), .channel_url = json_str(o, "channel_url"),
        .thumb = json_str(o, "thumb"), .published = json_str(o, "published"),
        .duration_s = json_int(o, "duration", -1), .views = json_int(o, "views", -1),
        .live = json_bool(o, "live", false), .is_list = json_bool(o, "is_list", false),
    };
    v.duration_s = CLAMP(v.duration_s, -1, 100000000);
    if (!bounded(v.url, true))
        return NULL;
    Item *it = item_new(&v);
    it->pos_us = CLAMP(json_int(o, "pos", 0), 0, (i64)100000000 * 1000000);
    it->at = MAX(json_int(o, "at", 0), 0);
    return it;
}

void items_insert(Items *l, int at, Item *it)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->v = xrealloc(l->v, mul_size((size_t)l->cap, sizeof *l->v));
    }
    at = CLAMP(at, 0, l->n);
    memmove(l->v + at + 1, l->v + at, (size_t)(l->n - at) * sizeof *l->v);
    l->v[at] = it;
    l->n++;
}

void items_add(Items *l, Item *it)
{
    items_insert(l, l->n, it);
}

void items_remove(Items *l, int i)
{
    if (i < 0 || i >= l->n)
        return;
    free(l->v[i]);
    l->n--;
    memmove(l->v + i, l->v + i + 1, (size_t)(l->n - i) * sizeof *l->v);
}

void items_trim(Items *l, int max)
{
    while (l->n > max)
        free(l->v[--l->n]);
}

void items_clear(Items *l)
{
    items_trim(l, 0);
    free(l->v);
    *l = (Items){0};
}

int items_find(const Items *l, Str key)
{
    if (key.n)
        for (int i = 0; i < l->n; i++)
            if (str_eq(item_key(&l->v[i]->v), key))
                return i;
    return -1;
}

void items_json(Buf *b, const Items *l, int max)
{
    buf_str(b, "[");
    for (int i = 0; i < l->n && i < max; i++) {
        if (i)
            buf_str(b, ",");
        item_json(b, l->v[i]);
    }
    buf_str(b, "]");
}

void items_parse(Items *l, const J *arr, int max)
{
    if (!arr || arr->kind != J_ARR)
        return;
    for (const J *o = arr->child; o && l->n < max; o = o->next) {
        Item *it = item_parse(o);
        if (it)
            items_add(l, it);
    }
}
