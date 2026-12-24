// Turns the worker's JSON into results. Everything is copied: the JSON is gone after the call.
#include "worker_client.h"
#include <stdlib.h>

enum { MAX_ITEMS = 200, MAX_STREAMS = 400 };

static XResult *result(u64 ticket, XKind kind)
{
    XResult *r = NEW(XResult);
    r->ticket = ticket;
    r->kind = kind;
    r->final = true;
    return r;
}

static Str copy(Arena *a, Str s)
{
    return (Str){str_c(a, s), s.n};
}

static Str field(Arena *a, const J *j, const char *name)
{
    return copy(a, json_str(j, name));
}

static bool web(Str url)
{
    return str_starts(url, S("https://")) || str_starts(url, S("http://"));
}

static i32 small(const J *j, const char *name)
{
    return (i32)CLAMP(json_int(j, name, 0), 0, INT32_MAX);
}

XResult *xr_error(u64 ticket, XKind kind, XError error, Str message)
{
    XResult *r = result(ticket, kind);
    r->error = error;
    r->message = copy(&r->arena, message);
    return r;
}

static XError error_code(Str s)
{
    static const struct { const char *name; XError code; } codes[] = {
        {"offline", XE_OFFLINE}, {"unavailable", XE_UNAVAILABLE}, {"login", XE_LOGIN}, {"cancelled", XE_CANCELLED}};
    for (int i = 0; i < COUNT(codes); ++i)
        if (str_eq(s, str(codes[i].name)))
            return codes[i].code;
    return XE_BROKEN;
}

static XVideo video(Arena *a, const J *j)
{
    return (XVideo){
        .id = field(a, j, "id"), .url = field(a, j, "url"), .title = field(a, j, "title"),
        .channel = field(a, j, "channel"), .channel_url = field(a, j, "channel_url"),
        .thumb = field(a, j, "thumb"), .published = field(a, j, "published"),
        .duration_s = json_int(j, "duration", -1), .views = json_int(j, "views", -1),
        .live = json_bool(j, "live", false), .is_list = json_bool(j, "is_list", false)};
}

static int length(const J *array, int limit)
{
    return array && array->kind == J_ARR ? CLAMP(array->count, 0, limit) : 0;
}

static const char *headers(Arena *a, const J *j)
{
    Buf b = {0};
    for (const J *h = j && j->kind == J_OBJ ? j->child : NULL; h; h = h->next) {
        if (h->kind != J_STR || !h->key.n || memchr(h->key.p, '\n', h->key.n) || memchr(h->str.p, '\n', h->str.n) ||
            memchr(h->key.p, '\r', h->key.n) || memchr(h->str.p, '\r', h->str.n))
            continue;
        buf_add(&b, h->key.p, h->key.n);
        buf_str(&b, ": ");
        buf_add(&b, h->str.p, h->str.n);
        buf_str(&b, "\r\n");
    }
    const char *out = str_c(a, (Str){b.p, b.n});
    buf_free(&b);
    return out;
}

static void streams(XResult *r, const J *array)
{
    Arena *a = &r->arena;
    int n = length(array, MAX_STREAMS);
    r->streams = arena_alloc(a, mul_size((size_t)n, sizeof(*r->streams)));
    const J *s = n ? array->child : NULL;
    for (int i = 0; i < n && s; ++i, s = s->next) {
        if (!web(json_str(s, "url")))
            continue;
        r->streams[r->n_streams++] = (PipeStream){
            .size = sizeof(PipeStream), .id = str_c(a, json_str(s, "id")), .url = str_c(a, json_str(s, "url")),
            .headers = headers(a, json_get(s, "headers")), .vcodec = str_c(a, json_str(s, "vcodec")),
            .acodec = str_c(a, json_str(s, "acodec")), .height = small(s, "height"), .fps = small(s, "fps"),
            .bitrate = small(s, "bitrate"), .bytes = MAX(json_int(s, "bytes", 0), 0),
            .hls = json_bool(s, "hls", false)};
    }
}

static void captions(XResult *r, const J *array)
{
    Arena *a = &r->arena;
    int n = length(array, MAX_ITEMS);
    r->captions = arena_alloc(a, mul_size((size_t)n, sizeof(*r->captions)));
    const J *c = n ? array->child : NULL;
    for (int i = 0; i < n && c; ++i, c = c->next)
        if (web(json_str(c, "url")))
            r->captions[r->n_captions++] = (XCaption){field(a, c, "lang"), field(a, c, "name"), field(a, c, "url"),
                                                      json_bool(c, "auto", false)};
}

static void chapters(XResult *r, const J *array)
{
    int n = length(array, 100);
    r->chapters = arena_alloc(&r->arena, mul_size((size_t)n, sizeof(*r->chapters)));
    const J *c = n ? array->child : NULL;
    for (int i = 0; i < n && c; ++i, c = c->next) {
        i64 at = json_int(c, "at", -1);
        if (at >= 0 && at < 100000000 && (!r->n_chapters || at > r->chapters[r->n_chapters - 1].at_s))
            r->chapters[r->n_chapters++] = (XChapter){at, field(&r->arena, c, "title")};
    }
}

XResult *xr_parse(u64 ticket, XKind kind, const J *j)
{
    if (!json_bool(j, "ok", false))
        return xr_error(ticket, kind, error_code(json_str(j, "error")), json_str(j, "message"));
    XResult *r = result(ticket, kind);
    Arena *a = &r->arena;
    if (kind == X_RESOLVE) {
        r->video = video(a, json_get(j, "video"));
        r->description = field(a, j, "description");
        streams(r, json_get(j, "streams"));
        captions(r, json_get(j, "captions"));
        chapters(r, json_get(j, "chapters"));
        return r;
    }
    if (kind == X_EXTRA) {
        const J *list = json_get(j, "skips");
        int count = length(list, 60);
        r->skips = arena_alloc(a, mul_size((size_t)count, sizeof(*r->skips)));
        for (const J *s = count ? list->child : NULL; s && r->n_skips < count; s = s->next) {
            XSkip k = {json_int(s, "from", -1), json_int(s, "to", -1), (int)CLAMP(json_int(s, "level", 3), 1, 3)};
            if (k.from_ms >= 0 && k.to_ms > k.from_ms && k.to_ms < INT64_C(1000000000))
                r->skips[r->n_skips++] = k;
        }
        r->likes = json_int(j, "likes", -1);
        r->dislikes = json_int(j, "dislikes", -1);
        return r;
    }
    if (kind == X_SUGGEST) {
        const J *words = json_get(j, "words");
        int count = length(words, 20);
        r->words = arena_alloc(a, mul_size((size_t)count, sizeof(*r->words)));
        for (const J *w = count ? words->child : NULL; w && r->n_words < count; w = w->next)
            if (w->kind == J_STR && w->str.n && w->str.n < 400)
                r->words[r->n_words++] = copy(a, w->str);
        return r;
    }
    const J *array = json_get(j, kind == X_COMMENTS ? "comments" : "items");
    int n = length(array, MAX_ITEMS);
    const J *e = n ? array->child : NULL;
    r->more = json_bool(j, "more", false);
    if (kind == X_COMMENTS) {
        r->comments = arena_alloc(a, mul_size((size_t)n, sizeof(*r->comments)));
        for (int i = 0; i < n && e; ++i, e = e->next)
            r->comments[r->n_comments++] = (XComment){field(a, e, "author"), field(a, e, "text"),
                                                      field(a, e, "published"), json_int(e, "likes", -1)};
        return r;
    }
    if (kind == X_LIST)
        r->video = video(a, json_get(j, "list"));
    r->items = arena_alloc(a, mul_size((size_t)n, sizeof(*r->items)));
    for (int i = 0; i < n && e; ++i, e = e->next)
        if (web(json_str(e, "url")))
            r->items[r->n_items++] = video(a, e);
    return r;
}

void xresult_free(XResult *r)
{
    if (!r)
        return;
    Arena a = r->arena;
    arena_free(&a);
    free(r);
}
