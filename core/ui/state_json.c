// Everything one core tells the next: where the viewer is, what is on the screen, what is moving. Numbers are
// integers; lengths are pixels * 1024 and refer to "scale". Unknown keys are ignored, missing ones have defaults.
#include <math.h>
#include <stdlib.h>

#include "ui.h"

enum { SAVED_ITEMS = 240 };
#define SECOND ((i64)1000000)

static long long fix(float v) { return (long long)lroundf(CLAMP(v, -1e6f, 1e6f) * 1024); }
static float unfix(const J *o, const char *key) { return (float)CLAMP(json_int(o, key, 0), -(INT64_C(1) << 30), INT64_C(1) << 30) / 1024; }

static void put_id(Buf *b, const char *key, u64 id) { buf_fmt(b, ",\"%s\":\"%llx\"", key, (unsigned long long)id); }

static u64 hex(Str s)
{
    u64 v = 0;
    for (size_t i = 0; i < s.n && i < 16; i++) {
        char c = s.p[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0)
            return 0;
        v = v << 4 | (u64)d;
    }
    return v;
}

static void put_str(Buf *b, const char *key, const char *s)
{
    buf_fmt(b, ",\"%s\":", key);
    buf_json_str(b, str(s));
}

static void put_bool(Buf *b, const char *key, bool on) { buf_fmt(b, ",\"%s\":%s", key, on ? "true" : "false"); }

// Points in time travel as what is left of them.
static void put_left(Buf *b, const char *key, u64 until, u64 now)
{
    buf_fmt(b, ",\"%s\":%llu", key, until > now ? (unsigned long long)((until - now) / 1000000) : 0ull);
}

static u64 get_left(const J *o, const char *key, u64 now)
{
    u64 ms = (u64)CLAMP(json_int(o, key, 0), 0, 3 * 3600000);
    return ms ? now + ms * 1000000 : 0;
}

static void scroll_json(Buf *b, const Scroll *s)
{
    buf_fmt(b, "{\"pos\":%lld,\"vel\":%lld,\"target\":%lld,\"max\":%lld,\"mode\":%d}", fix(s->pos), fix(s->vel), fix(s->target),
            fix(s->max), s->mode == SCROLL_DRAG ? SCROLL_REST : (int)s->mode);
}

static void scroll_parse(Scroll *s, const J *o)
{
    *s = (Scroll){.pos = unfix(o, "pos"), .vel = unfix(o, "vel"), .target = unfix(o, "target"), .max = unfix(o, "max"),
                  .mode = (ScrollMode)CLAMP(json_int(o, "mode", 0), 0, SCROLL_FLING)};
}

static void page_json(Buf *b, const Page *p)
{
    static const char *const kinds[PG_KINDS] = {
        [PG_HOME] = "home", [PG_TOPICS] = "topics", [PG_SEARCH] = "search", [PG_LIST] = "list", [PG_LIBRARY] = "library",
        [PG_SETTINGS] = "settings", [PG_WATCH] = "watch", [PG_QUEUE] = "queue"};
    buf_fmt(b, "{\"kind\":\"%s\",\"tab\":%d,\"error\":%d", kinds[p->kind], p->tab, (int)p->error);
    put_str(b, "query", p->query);
    put_str(b, "message", p->message);
    put_id(b, "focus", p->focus);
    put_bool(b, "more", p->more || p->items.n > SAVED_ITEMS);
    put_bool(b, "asked", p->asked);
    put_bool(b, "live", p->live);
    buf_str(b, ",\"scroll\":");
    scroll_json(b, &p->scroll);
    buf_str(b, ",\"rows\":[");
    for (int i = 0; i < PAGE_ROWS; i++) {
        buf_str(b, i ? "," : "");
        scroll_json(b, &p->rows[i]);
    }
    buf_str(b, "],\"items\":");
    items_json(b, &p->items, SAVED_ITEMS);
    if (p->about) {
        buf_str(b, ",\"about\":");
        item_json(b, p->about);
    }
    buf_str(b, "}");
}

static Page *page_parse(Arena *a, const J *o)
{
    static const struct { Str name; PageKind kind; } kinds[] = {{S("home"), PG_HOME}, {S("topics"), PG_TOPICS}, {S("search"), PG_SEARCH}, {S("list"), PG_LIST},
        {S("library"), PG_LIBRARY}, {S("settings"), PG_SETTINGS}, {S("watch"), PG_WATCH}, {S("queue"), PG_QUEUE}};
    for (int i = 0; i < COUNT(kinds); i++) {
        if (!str_eq(json_str(o, "kind"), kinds[i].name))
            continue;
        Page *p = page_new(kinds[i].kind, str_c(a, json_str(o, "query")));
        p->tab = (int)CLAMP(json_int(o, "tab", 0), 0, 40);
        p->error = (XError)CLAMP(json_int(o, "error", 0), 0, XE_CANCELLED);
        scopy(p->message, sizeof p->message, str_c(a, json_str(o, "message")));
        p->focus = hex(json_str(o, "focus"));
        p->more = json_bool(o, "more", false);
        p->asked = json_bool(o, "asked", false);
        p->live = json_bool(o, "live", false);
        scroll_parse(&p->scroll, json_get(o, "scroll"));
        for (int k = 0; k < PAGE_ROWS; k++)
            scroll_parse(&p->rows[k], json_at(json_get(o, "rows"), k));
        items_parse(&p->items, json_get(o, "items"), SAVED_ITEMS);
        p->about = json_get(o, "about") ? item_parse(json_get(o, "about")) : NULL;
        return p;
    }
    return NULL;   // a kind of page this version does not have
}

static void details_json(Buf *b, const Watch *w, i64 pos)
{
    buf_str(b, ",\"heights\":[");
    for (int i = 0; i < w->n_heights; i++)
        buf_fmt(b, "%s%d", i ? "," : "", w->heights[i]);
    buf_str(b, "],\"chapters\":[");
    for (int i = 0; i < w->n_chapters; i++) {
        buf_fmt(b, "%s{\"at\":%lld", i ? "," : "", (long long)w->chapters[i].at_us);
        put_str(b, "title", w->chapters[i].title);
        buf_str(b, "}");
    }
    buf_str(b, "],\"skips\":[");
    for (int i = 0; i < w->n_skips; i++)
        buf_fmt(b, "%s[%lld,%lld,%d,%d]", i ? "," : "", (long long)w->skips[i].from_us, (long long)w->skips[i].to_us, w->skips[i].level,
                w->skips[i].done);
    buf_fmt(b, "],\"panel\":%d,\"extra\":%s,\"likes\":%lld,\"dislikes\":%lld,\"tracks\":[", w->panel, w->extra_asked && !w->t_extra ? "true" : "false",
            (long long)w->likes, (long long)w->dislikes);
    for (int i = 0; i < w->n_tracks; i++) {
        const Track *t = &w->tracks[i];
        buf_fmt(b, "%s{\"auto\":%s", i ? "," : "", t->automatic ? "true" : "false");
        put_str(b, "lang", t->lang);
        put_str(b, "name", t->name);
        put_str(b, "url", t->url);
        buf_str(b, "}");
    }
    // The captions around this moment, so that none is missing while the file is fetched again.
    buf_str(b, "],\"cues\":[");
    for (int i = 0, n = 0; i < w->captions.n && n < 40; i++) {
        const Cue *c = &w->captions.cues[i];
        if (c->to_us < pos - 5 * SECOND || c->from_us > pos + 40 * SECOND)
            continue;
        buf_fmt(b, "%s{\"from\":%lld,\"to\":%lld,\"text\":", n++ ? "," : "", (long long)c->from_us, (long long)c->to_us);
        buf_json_str(b, c->text);
        buf_str(b, "}");
    }
    buf_str(b, "],\"comments\":[");
    for (int i = 0; i < w->n_comments; i++) {
        const Comment *c = &w->comments[i];
        buf_fmt(b, "%s{\"likes\":%lld", i ? "," : "", (long long)c->likes);
        put_str(b, "author", c->author);
        put_str(b, "text", c->text);
        put_str(b, "published", c->published);
        buf_str(b, "}");
    }
    buf_str(b, "],\"related\":");
    items_json(b, &w->related, SAVED_ITEMS);
}

static void watch_json(Buf *b, const Ui *ui)
{
    const Watch *w = &ui->w;
    u64 now = ui->now;
    i64 pos = w->player.ops || w->seek_us ? watch_position(ui) : 0;
    buf_str(b, ",\"watch\":{\"video\":");
    item_json(b, w->video);
    if (w->description)
        put_str(b, "description", w->description);
    buf_fmt(b, ",\"start\":%lld,\"rate\":%d,\"max_height\":%d,\"track\":%d,\"error\":%d", (long long)(w->player.ops ? pos : w->start_us),
            (int)lroundf(w->rate * 100), w->max_height, w->track, (int)w->error);
    put_str(b, "message", w->message);
    put_bool(b, "final", w->final);
    put_bool(b, "paused", w->paused);
    put_bool(b, "immersive", w->immersive);
    put_bool(b, "description_open", w->description_open);
    put_bool(b, "next_cancelled", w->next_cancelled);
    put_bool(b, "related_done", w->related_done);
    put_bool(b, "comments_done", w->comments_done);
    put_bool(b, "comments_more", w->comments_more);
    put_bool(b, "comments_asked", w->comments_asked && !w->t_comments);
    put_left(b, "controls", w->controls_until, now);
    put_left(b, "next", w->next_at, now);
    if (now < w->seek_until) {
        put_left(b, "seek_left", w->seek_until, now);
        buf_fmt(b, ",\"seek\":%lld", (long long)w->seek_us);
    }
    buf_fmt(b, ",\"rect\":[%lld,%lld,%lld,%lld]", fix(w->rect.x), fix(w->rect.y), fix(w->rect.w), fix(w->rect.h));
    details_json(b, w, pos);
    buf_str(b, "}");
}

static char *get_copy(Arena *a, const J *o, const char *key) { return xstrdup(str_c(a, json_str(o, key))); }

static void details_parse(Ui *ui, Arena *a, const J *o)
{
    Watch *w = &ui->w;
    const J *list = json_get(o, "heights");
    for (const J *e = list ? list->child : NULL; e && w->n_heights < MAX_HEIGHTS; e = e->next)
        if (e->kind == J_NUM && e->num >= 1 && e->num <= 10000)
            w->heights[w->n_heights++] = (int)e->num;
    list = json_get(o, "chapters");
    for (const J *e = list ? list->child : NULL; e && w->n_chapters < MAX_CHAPTERS; e = e->next)
        w->chapters[w->n_chapters++] = (Chapter){MAX(json_int(e, "at", 0), 0), get_copy(a, e, "title")};
    list = json_get(o, "skips");
    for (const J *e = list ? list->child : NULL; e && w->n_skips < MAX_SKIPS; e = e->next) {
        i64 v[4] = {0};
        for (int i = 0; i < 4; i++) {
            const J *part = json_at(e, i);
            v[i] = part && part->kind == J_NUM ? (i64)CLAMP(part->num, 0, 1e15) : 0;
        }
        w->skips[w->n_skips++] = (Skip){v[0], v[1], (int)CLAMP(v[2], 1, 3), v[3] != 0};
    }
    w->panel = (int)CLAMP(json_int(o, "panel", 0), 0, PANEL_KINDS - 1);
    w->extra_asked = json_bool(o, "extra", false);
    w->likes = json_int(o, "likes", -1);
    w->dislikes = json_int(o, "dislikes", -1);
    w->begun = true;
    list = json_get(o, "tracks");
    for (const J *e = list ? list->child : NULL; e && w->n_tracks < MAX_TRACKS; e = e->next)
        w->tracks[w->n_tracks++] = (Track){get_copy(a, e, "lang"), get_copy(a, e, "name"), get_copy(a, e, "url"),
                                           json_bool(e, "auto", false)};
    w->track = (int)CLAMP(json_int(o, "track", -1), -1, w->n_tracks - 1);
    list = json_get(o, "comments");
    int n = list ? MIN(list->count, 1000) : 0;
    if (n > 0)
        w->comments = NEW_N(Comment, n);
    for (const J *e = n > 0 ? list->child : NULL; e && w->n_comments < n; e = e->next)
        w->comments[w->n_comments++] = (Comment){get_copy(a, e, "author"), get_copy(a, e, "text"), get_copy(a, e, "published"),
                                                 json_int(e, "likes", 0), 0};
    items_parse(&w->related, json_get(o, "related"), SAVED_ITEMS);
    if (w->track < 0)
        return;
    list = json_get(o, "cues");
    n = list ? MIN(list->count, 40) : 0;
    if (n > 0) {
        w->captions.cues = arena_alloc(&w->captions.arena, (size_t)n * sizeof(Cue));
        for (const J *e = list->child; e && w->captions.n < n; e = e->next)
            w->captions.cues[w->captions.n++] = (Cue){json_int(e, "from", 0), json_int(e, "to", 0),
                                                      str_dup(&w->captions.arena, json_str(e, "text"))};
    }
    caption_load_start(ui, &w->tracks[w->track]);
}

static void watch_parse(Ui *ui, Arena *a, const J *o)
{
    Watch *w = &ui->w;
    w->video = o ? item_parse(json_get(o, "video")) : NULL;
    if (!w->video)
        return;
    if (json_get(o, "description"))
        w->description = get_copy(a, o, "description");
    w->start_us = w->seek_us = CLAMP(json_int(o, "start", 0), 0, INT64_C(100000000) * SECOND);
    w->rate = (float)CLAMP(json_int(o, "rate", 100), 25, 400) / 100;
    w->max_height = (int)CLAMP(json_int(o, "max_height", -1), -1, 4320);
    w->error = (XError)CLAMP(json_int(o, "error", 0), 0, XE_CANCELLED);
    scopy(w->message, sizeof w->message, str_c(a, json_str(o, "message")));
    w->final = json_bool(o, "final", false);
    w->paused = json_bool(o, "paused", false);
    w->immersive = json_bool(o, "immersive", false);
    w->description_open = json_bool(o, "description_open", false);
    w->next_cancelled = json_bool(o, "next_cancelled", false);
    w->related_done = json_bool(o, "related_done", false);
    w->comments_done = json_bool(o, "comments_done", false);
    w->comments_more = json_bool(o, "comments_more", false);
    w->comments_asked = json_bool(o, "comments_asked", false);
    w->controls_until = get_left(o, "controls", ui->now);
    w->next_at = get_left(o, "next", ui->now);
    w->seek_until = get_left(o, "seek_left", ui->now);
    w->seek_us = json_int(o, "seek", w->seek_us);
    w->kept_at = ui->now;
    const J *r = json_get(o, "rect");
    float v[4] = {0};
    for (int i = 0; i < 4; i++) {
        const J *e = json_at(r, i);
        v[i] = e && e->kind == J_NUM ? (float)CLAMP(e->num, -1e9, 1e9) / 1024 : 0;
    }
    w->rect = (Rect){v[0], v[1], v[2], v[3]};
    details_parse(ui, a, o);
}

void state_json(Buf *b, Ui *ui)
{
    const Input *in = &ui->in;
    buf_fmt(b, "{\"version\":1,\"scale\":%lld", fix(ui->u));
    buf_str(b, ",\"pages\":[");
    for (int i = 0; i < ui->n_pages; i++) {
        buf_str(b, i ? "," : "");
        page_json(b, ui->pages[i]);
    }
    buf_str(b, "]");
    put_id(b, "focus", ui->focus);
    put_id(b, "hot", ui->hot);
    put_id(b, "key", ui->key_last);
    buf_fmt(b, ",\"layer\":%d", ui->key_layer);
    put_bool(b, "keys", in->keys);
    buf_fmt(b, ",\"pointer\":[%lld,%lld]", fix(in->x), fix(in->y));
    put_bool(b, "touch", in->touch);
    buf_fmt(b, ",\"field\":{\"cursor\":%d,\"anchor\":%d,\"shift\":%lld", ui->field.cursor, ui->field.anchor, fix(ui->field.shift));
    put_bool(b, "active", ui->field.active);
    put_str(b, "text", ui->field.text);
    buf_str(b, "}");
    if (ui->suggest.n) {
        buf_str(b, ",\"suggest\":{\"words\":[");
        for (int i = 0; i < ui->suggest.n; i++) {
            buf_str(b, i ? "," : "");
            buf_json_str(b, str(ui->suggest.words[i]));
        }
        buf_str(b, "]");
        put_str(b, "text", ui->suggest.text);
        buf_str(b, "}");
    }
    if (ui->menu.kind) {
        buf_fmt(b, ",\"menu\":{\"kind\":%d,\"place\":%d,\"x\":%lld,\"y\":%lld", (int)ui->menu.kind, ui->menu.place, fix(ui->menu.x),
                fix(ui->menu.y));
        put_id(b, "back", ui->menu.back);
        put_id(b, "target", ui->menu.target);
        buf_fmt(b, ",\"now\":%d", ui->menu.now);
        if (ui->menu.names)
            put_str(b, "names", ui->menu.names);
        if (ui->menu.item) {
            buf_str(b, ",\"item\":");
            item_json(b, ui->menu.item);
        }
        buf_str(b, "}");
    }
    put_left(b, "sleep", ui->sleep_at, ui->now);
    put_bool(b, "sleep_end", ui->sleep_end);
    put_str(b, "toast", ui->toast);
    put_left(b, "toast_left", ui->toast_until, ui->now);
    buf_str(b, ",\"motion\":[");
    for (int i = 0, n = 0; i < MAX_ANIMS; i++)
        if (ui->anims[i].id && ui->anims[i].value > 0 && ui->tick - ui->anims[i].used < 3)
            buf_fmt(b, "%s[\"%llx\",%lld]", n++ ? "," : "", (unsigned long long)ui->anims[i].id, fix(ui->anims[i].value));
    buf_str(b, "],\"pictures\":[");
    for (int i = 0; i < ui->n_pictures; i++) {
        buf_str(b, i ? "," : "");
        buf_json_str(b, ui->pictures[i]);
    }
    buf_str(b, "]");
    if (ui->w.video)
        watch_json(b, ui);
    put_bool(b, "unsaved", ui->store.dirty);
    buf_str(b, ",\"store\":");
    store_json(b, &ui->store);
    buf_str(b, "}");
}

static void anims_parse(Ui *ui, const J *list)
{
    for (const J *e = list && list->kind == J_ARR ? list->child : NULL; e; e = e->next) {
        const J *id = json_at(e, 0), *v = json_at(e, 1);
        if (id && id->kind == J_STR && v && v->kind == J_NUM)
            anim_set(ui, hex(id->str), (float)CLAMP(v->num, 0, 1024) / 1024);
    }
}

void state_adopt(Ui *ui, Str json)
{
    Arena a = {0};
    const J *o = json_parse(&a, json);
    if (!o || o->kind != J_OBJ) {
        LOGW("the state from the last core is not readable, starting at Home");
        arena_free(&a);
        return;
    }
    ui->now = now_ns();
    if (json_get(o, "store")) {
        store_adopt(&ui->store, json_get(o, "store"));
        if (json_bool(o, "unsaved", false))
            store_changed(&ui->store);
    }
    const J *pages = json_get(o, "pages");
    for (const J *e = pages ? pages->child : NULL; e && ui->n_pages < MAX_PAGES; e = e->next) {
        Page *p = page_parse(&a, e);
        if (p && ui->n_pages == 1 && p->kind == PG_HOME) {   // the root is there already
            page_free(ui->pages[0]);
            ui->pages[0] = p;
        } else if (p) {
            ui->pages[ui->n_pages++] = p;
        }
    }
    ui->focus = hex(json_str(o, "focus"));
    ui->hot = hex(json_str(o, "hot"));
    ui->key_last = hex(json_str(o, "key"));
    ui->key_layer = (int)CLAMP(json_int(o, "layer", 0), 0, 2);
    ui->in.keys = json_bool(o, "keys", false);
    ui->in.touch = json_bool(o, "touch", false);
    const J *at = json_get(o, "pointer");
    if (at && at->count == 2 && json_at(at, 0)->kind == J_NUM && json_at(at, 1)->kind == J_NUM) {
        ui->in.x = (float)CLAMP(json_at(at, 0)->num, -1e9, 1e9) / 1024;
        ui->in.y = (float)CLAMP(json_at(at, 1)->num, -1e9, 1e9) / 1024;
    }
    const J *f = json_get(o, "field");
    field_set(&ui->field, json_str(f, "text"));
    int cursor = (int)CLAMP(json_int(f, "cursor", 0), 0, ui->field.len), anchor = (int)CLAMP(json_int(f, "anchor", 0), 0, ui->field.len);
    while (cursor > 0 && ((u8)ui->field.text[cursor] & 0xc0) == 0x80) cursor--;
    while (anchor > 0 && ((u8)ui->field.text[anchor] & 0xc0) == 0x80) anchor--;
    ui->field.cursor = cursor;
    ui->field.anchor = anchor;
    ui->field.shift = unfix(f, "shift");
    ui->field.active = json_bool(f, "active", false);
    const J *said = json_get(o, "suggest"), *list = json_get(said, "words");
    for (const J *e = list && list->kind == J_ARR ? list->child : NULL; e && ui->suggest.n < COUNT(ui->suggest.words); e = e->next)
        if (e->kind == J_STR)
            ui->suggest.words[ui->suggest.n++] = xstrdup(str_c(&a, e->str));
    scopy(ui->suggest.text, sizeof ui->suggest.text, str_c(&a, json_str(said, "text")));
    const J *m = json_get(o, "menu");
    MenuKind kind = (MenuKind)CLAMP(json_int(m, "kind", 0), 0, MENU_KINDS - 1);
    Item *item = json_get(m, "item") ? item_parse(json_get(m, "item")) : NULL;
    watch_parse(ui, &a, json_get(o, "watch"));
    if (kind && (kind == MENU_VIDEO || kind == MENU_LISTS || kind == MENU_NEW_LIST ? item != NULL : kind == MENU_CHOICE ? json_get(m, "names") != NULL : ui->w.video != NULL)) {
        ui->menu = (Menu){.kind = kind, .item = item, .place = (int)CLAMP(json_int(m, "place", 0), 0, CARD_PLACES - 1), .x = unfix(m, "x"),
                          .y = unfix(m, "y"), .back = hex(json_str(m, "back")), .target = hex(json_str(m, "target")),
                          .now = (int)json_int(m, "now", 0), .names = json_get(m, "names") ? get_copy(&a, m, "names") : NULL};
    } else {
        free(item);
    }
    scopy(ui->toast, sizeof ui->toast, str_c(&a, json_str(o, "toast")));
    ui->sleep_at = get_left(o, "sleep", ui->now);
    ui->sleep_end = json_bool(o, "sleep_end", false);
    ui->toast_until = get_left(o, "toast_left", ui->now);
    anims_parse(ui, json_get(o, "motion"));
    arena_free(&a);
}

int state_pictures(Arena *a, Str json, Str *out, int max)
{
    const J *o = json_parse(a, json), *list = json_get(o, "pictures");
    int n = 0;
    for (const J *e = list && list->kind == J_ARR ? list->child : NULL; e && n < max; e = e->next)
        if (e->kind == J_STR)
            out[n++] = e->str;
    return n;
}
